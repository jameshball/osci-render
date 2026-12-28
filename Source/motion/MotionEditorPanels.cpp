#include "MotionEditor.h"
#include "import/TimedTextFiles.h"
#include "ui/TextSourceEditor.h"
#include "ui/CanvasSizeEditor.h"
#include "ui/MarkerPanel.h"
#include "ui/GeneratorIcons.h"
#include "ui/MenuIcons.h"
#include "ui/SourceKind.h"
#include "ui/StylePictures.h"

// Each panel set up: the Scene, the Scope, the library of sources, effects and
// modulators, Properties, the timeline and the Graph.

namespace {
// Panel tabs at their natural width, in the panel title style.
void styleTabs(osci::TabBar& tabs) {
    tabs.setTabSpacing(1, 8);
    tabs.setFont(motion::style::title());
    tabs.setColour(osci::TabBar::backgroundColourId, osci::Colours::veryDark());
    tabs.setColour(osci::TabBar::textColourId, osci::Colours::textMuted());
    tabs.setColour(osci::TabBar::selectedTextColourId, osci::Colours::text());
    tabs.setColour(osci::TabBar::indicatorColourId, motion::style::accent());
    // The bar meets its panel's content, without rounded corners between.
    tabs.setRoundedFoot(false);
}
}

void MotionEditor::setUpScene() {
    sceneTools.move.setToggleState(true, juce::dontSendNotification);
    sceneTools.move.onClick = [this] { composition.setTool(MotionTransformTool::move); };
    sceneTools.rotate.onClick = [this] { composition.setTool(MotionTransformTool::rotate); };
    sceneTools.scale.onClick = [this] { composition.setTool(MotionTransformTool::scale); };
    sceneTools.anchor.onClick = [this] { composition.setTool(MotionTransformTool::anchor); };
    const auto centreAnchor = [this](motion::Id id) {
        const auto problem = composition.centreAnchor(id);
        if (problem.isNotEmpty()) { statusBar.show(problem); }
    };
    propertyInspector.onCentreAnchor = centreAnchor;
    // The tool shown chosen in the strip: none while picking parts.
    const auto showTool = [this](MotionTransformTool tool, bool partMode) {
        sceneTools.move.setToggleState(!partMode && tool == MotionTransformTool::move, juce::dontSendNotification);
        sceneTools.rotate.setToggleState(!partMode && tool == MotionTransformTool::rotate, juce::dontSendNotification);
        sceneTools.scale.setToggleState(!partMode && tool == MotionTransformTool::scale, juce::dontSendNotification);
        sceneTools.anchor.setToggleState(!partMode && tool == MotionTransformTool::anchor, juce::dontSendNotification);
    };
    composition.onToolChanged = [showTool](MotionTransformTool tool) { showTool(tool, false); };
    sceneTools.parts.onClick = [this] { composition.setPartMode(true); };
    addChildComponent(partPickTools);
    sceneTools.keepOpenOver(partPickTools);
    sceneTools.onPlaced = [this] { placePartPick(); };
    partPickTools.box.onClick = [this] { composition.setPartPick(MotionCompositionView::PartPick::box); };
    partPickTools.lasso.onClick = [this] { composition.setPartPick(MotionCompositionView::PartPick::lasso); };
    partPickTools.connected.onClick = [this] { composition.setPartPick(MotionCompositionView::PartPick::pieces); };
    composition.onPartModeChanged = [this, showTool](bool active) {
        sceneTools.parts.setToggleState(active, juce::dontSendNotification);
        showTool(composition.viewState().tool, active);
        resized();
    };
    // Extract asks for the part's name first, beside the bar it came from.
    composition.onExtractParts = [this](const std::map<motion::Id, MotionCompositionView::Picked>& picks) {
        const auto* clip = picks.empty() ? nullptr : motion::findClip(processor.document.project(), picks.begin()->first);
        const auto asset = clip != nullptr ? motion::findAsset(processor.document.project().assets, clip->asset) : nullptr;
        const auto stem = asset == nullptr ? juce::String("Part") : asset->name.containsChar('.') ? asset->name.upToLastOccurrenceOf(".", false, false) : asset->name;
        auto panel = std::make_unique<MotionExtractPanel>(stem + " part");
        auto* shown = panel.get();
        panel->onApply = [this, picks, shown](juce::String name) {
            dismissPopover(shown);
            extractParts(picks, name);
        };
        showPopover(std::move(panel), getLocalArea(&composition, composition.extractAnchor()));
    };
    composition.onStatus = [this](const juce::String& message) { if (message.isNotEmpty()) { statusBar.show(message, MotionStatusBar::Kind::warning); } };
    composition.onSelectClips = [this](const std::vector<motion::Id>& ids, MotionCompositionView::SelectionChange change) {
        using Change = MotionCompositionView::SelectionChange;
        const auto& current = timeline.selectedClipIds();
        std::vector<motion::Id> chosen;
        if (change == Change::toggle) {
            // The clicked object leads the selection, or leaves it.
            for (const auto id : ids) {
                if (!current.contains(id)) { chosen.push_back(id); }
            }
            for (const auto id : current) {
                if (std::find(ids.begin(), ids.end(), id) == ids.end()) { chosen.push_back(id); }
            }
        } else {
            if (change == Change::add) { chosen.assign(current.begin(), current.end()); }
            for (const auto id : ids) {
                if (std::find(chosen.begin(), chosen.end(), id) == chosen.end()) { chosen.push_back(id); }
            }
        }
        timeline.selectClips(chosen);
    };
    sceneTools.path.onClick = [this] { composition.setMotionPathVisible(sceneTools.path.getToggleState()); };
    sceneTools.faces.onClick = [this] { composition.setSolidView(sceneTools.faces.getToggleState()); };
    composition.onMotionPathChanged = [this](bool visible) { sceneTools.path.setToggleState(visible, juce::dontSendNotification); };
    sceneTools.fly.onClick = [this] { composition.setNavigating(!composition.isNavigating()); };
    composition.onNavigationChanged = [this](bool active) { sceneTools.fly.setToggleState(active, juce::dontSendNotification); };
    sceneTools.frame.onClick = [this] { composition.frameSelection(); };
    composition.onLookThrough = [this](motion::Id camera) { lookThrough(camera); };
    timeline.onLookThrough = [this](motion::Id camera) { lookThrough(camera); };
    sceneTools.lookThrough.onClick = [this] {
        setLookingThrough(sceneTools.lookThrough.getToggleState());
        resized();
    };
    composition.onDrivenCameraChanged = [this](motion::Id id) {
        sceneTools.lookThrough.setToggleState(id != 0, juce::dontSendNotification);
        refreshCameraTools();
        resized();
    };
    composition.onContextMenu = [this] { showSceneMenu(); };
    composition.onPrepared = [this] { timeline.beamChanged(); propertyInspector.refreshValues(); };
    propertyInspector.beamShare = [this](motion::Id id) -> std::optional<double> {
        const auto* prepared = composition.preparedComposition();
        if (prepared == nullptr) { return std::nullopt; }
        const auto& project = processor.document.project();
        const auto time = processor.position.load();
        const auto live = processor.liveSourcePreview();
        const auto& shares = beamShares.at(*prepared, time, live.get());
        // A group's share is everything it holds.
        if (motion::findGroup(project, id) != nullptr) {
            double total = 0;
            for (const auto& share : shares) {
                const auto* track = motion::findClipTrack(project, share.clip);
                if (track != nullptr && motion::groupHolds(project, id, track->group)) { total += share.fraction; }
            }
            return total;
        }
        const auto* clip = motion::findClip(project, id);
        if (clip == nullptr || !clip->contains(time, project.tempo())) { return std::nullopt; }
        return MotionBeamShares::of(shares, id);
    };
    timeline.beamComposition = [this] { return composition.preparedComposition(); };
    composition.onEffectMoved = [this](motion::Id effect, motion::Id owner, bool copy) { moveEffectTo(effect, owner, copy); };
    composition.onEffectMovePreview = [this](motion::Id effect, std::optional<motion::Id> owner) { previewEffectMove(effect, owner); };
    timeline.onEffectMoved = [this](motion::Id effect, motion::Id owner, bool copy) { moveEffectTo(effect, owner, copy); };
    composition.onPropertyEdited = [this](motion::Id id, const std::string& property) { selectCurveTarget(id, property, false, true); };
    composition.isSelected = [this](motion::Id id) { return timeline.selectedClipIds().contains(id); };
    composition.selectedObjects = [this] {
        const auto& ids = timeline.selectedClipIds();
        return std::vector<motion::Id>(ids.begin(), ids.end());
    };
    composition.onOpenSource = [this](motion::Id id) {
        const auto& project = processor.document.project();
        const auto* clip = motion::findClip(project, id);
        if (clip == nullptr) { return; }
        if (clip->composition != 0) { enterComposition(clip->id); return; }
        const auto asset = motion::findAsset(project.assets, clip->asset);
        if (asset == nullptr) { return; }
        if (motion::ui::isDrawing(*asset)) {
            showDrawingEditor(asset->id);
        } else if (asset->extension.equalsIgnoreCase(".txt") || asset->extension.equalsIgnoreCase(".lua") || asset->extension == motion::timedtext::extension) {
            assetLibrary.onBake(asset->id);
        }
    };
    composition.onEffectPreview = [this](const std::string& type, std::optional<motion::Id> owner) { previewEffect(type, owner); };
    composition.onEffectDropped = [this](const std::string& type, motion::Id owner) { addEffectTo(type, owner); };
    composition.onSelection = [this](motion::Id id) { select(id); };
}

void MotionEditor::setUpScope() {
    outputHeader.setName("Preview");
    using Control = VisualiserComponent::Control;
    scopeTools.textureOutput.onClick = [this] { visualiser.clickControl(Control::textureOutput, &scopeTools.textureOutput); };
    scopeTools.settings.onClick = [this] { visualiser.clickControl(Control::settings, &scopeTools.settings); };
    scopeTools.popout.onClick = [this] { visualiser.clickControl(Control::popout, &scopeTools.popout); };
    scopeTools.fullScreen.onClick = [this] { visualiser.clickControl(Control::fullScreen, &scopeTools.fullScreen); };
    visualiser.setFullScreenCallback([this](FullScreenMode mode) {
        const auto next = mode == FullScreenMode::TOGGLE ? !scopeFullScreen : mode == FullScreenMode::FULL_SCREEN;
        setScopeFullScreen(next);
    });
}

void MotionEditor::showCanvasSettings(juce::Component& anchor) {
    auto panel = std::make_unique<MotionCanvasSettings>(processor.recordingParameters.getCanvasSize());
    // The canvas size depends on nothing else, so other edits meanwhile don't stop it.
    const auto apply = popoverEdit(panel.get(), {}, Requires::sameProject);
    panel->onApply = [apply](VisualiserRenderSize size) {
        apply([size](motion::Document& document) {
            setProjectCanvas(document, size);
            return juce::Result::ok();
        });
    };
    showPopover(std::move(panel), getLocalArea(&anchor, anchor.getLocalBounds()));
}

void MotionEditor::pickCanvas(juce::Component& anchor, VisualiserRenderSize shown, std::function<void(VisualiserRenderSize)> picked) {
    auto panel = std::make_unique<MotionCanvasSettings>(shown);
    auto* content = panel.get();
    panel->onApply = [content, picked](VisualiserRenderSize size) {
        picked(size);
        dismissPopover(content);
    };
    showPopover(std::move(panel), getLocalArea(&anchor, anchor.getLocalBounds()));
}

void MotionEditor::setUpLibrary() {
    modulatorLibrary.onError = [this](const juce::String& text) { statusBar.show(text); };
    libraryTabs.setName("Library tabs");
    styleTabs(libraryTabs);
    libraryTabs.addTab("Sources");
    libraryTabs.addTab("Effects");
    libraryTabs.addTab("Modulators");
    libraryTabs.onSelectionChanged = [this](int index) {
        assetLibrary.setVisible(index == 0);
        importButton.setVisible(index == 0);
        effectLibrary.setVisible(index == 1);
        modulatorLibrary.setVisible(index == 2);
        if (index == 2) { modulatorLibrary.refresh(); }
        resized();
        // The page comes in from the side its tab is on.
        const auto from = juce::Point<float>(index > shownLibraryTab ? 4.0f : -4.0f, 0.0f);
        shownLibraryTab = index;
        for (auto* page : std::initializer_list<juce::Component*> {&assetLibrary, &importButton, &effectLibrary, &modulatorLibrary}) {
            if (page->isVisible()) { motion::style::enter(*page, from); }
        }
    };
    // Double-clicking an effect adds it to what Properties shows.
    effectLibrary.onInsert = [this](const std::string& type) { effectStack.addEffect(type); };
    propertyInspector.acceptsEffects = [this] { return effectStack.acceptsEffects(); };
    propertyInspector.onEffectDropped = [this](const std::string& type) { effectStack.addEffect(type); };
    propertyInspector.onEffectHover = [this](bool hover) { effectStack.setDropHover(hover); };
    effectLibrary.onSearchEverywhere = [this](const juce::String& query) { openSearch(query); };
    assetLibrary.onSearchEverywhere = [this](const juce::String& query) { openSearch(query); };
    importButton.onClick = [this] { showAddSourceMenu(); };
    assetLibrary.onReplace = [this](motion::Id id) { replaceSourceFile(id); };
    assetLibrary.onPrepare = [this](motion::Id id) { prepareVideos(id); };
    assetLibrary.onEditDrawing = [this](motion::Id id) { showDrawingEditor(id); };
    assetLibrary.onRemoveComposition = [this](motion::Id id) {
        const auto& definitions = processor.document.mainProject().definitions;
        const auto found = std::find_if(definitions.begin(), definitions.end(), [id](const auto& value) { return value->id == id; });
        if (found == definitions.end()) { return; }
        const auto expected = *found;
        const auto generation = processor.document.generation();
        const juce::Component::SafePointer<MotionEditor> owner(this);
        motion::ui::MessageSheet::show(*this, "Remove unused composition?",
            "Remove \"" + expected->name + "\" from the library? Shared media and child compositions remain available. You can undo this.",
            "Remove", [owner, id, generation, expected] {
                if (owner == nullptr || owner->processor.document.generation() != generation) { return; }
                const auto& current = owner->processor.document.mainProject().definitions;
                if (std::find(current.begin(), current.end(), expected) == current.end()) { return; }
                const auto result = owner->processor.document.removeComposition(id);
                if (result.failed()) { owner->statusBar.show(result.getErrorMessage()); }
            }, {}, true);
    };
    assetLibrary.onRemoveSource = [this](motion::Id id) {
        const auto asset = motion::findAsset(processor.document.mainProject().assets, id);
        if (asset == nullptr) { return; }
        const auto name = asset->name;
        int clips = 0;
        const auto result = processor.document.removeSource(id, clips);
        if (result.failed()) {
            statusBar.show(result.getErrorMessage(), MotionStatusBar::Kind::warning);
            return;
        }
        statusBar.show("Removed " + name + (clips == 0 ? juce::String() : clips == 1 ? juce::String(" and its clip") : " and its " + juce::String(clips) + " clips") + ".", MotionStatusBar::Kind::notice);
    };
    assetLibrary.onOpenComposition = [this](motion::Id id) { enterComposition(id, true); };
    assetLibrary.onMessage = [this](const juce::String& message, bool problem) { statusBar.show(message, problem ? MotionStatusBar::Kind::warning : MotionStatusBar::Kind::notice); };
    assetLibrary.onSelectUses = [this](motion::Id id) {
        std::vector<motion::Id> clips;
        for (const auto& track : processor.document.project().tracks) {
            for (const auto& clip : track.clips) { if (clip.asset == id) { clips.push_back(clip.id); } }
        }
        // None here: the selection stays, and the status bar says why.
        if (clips.empty()) {
            const auto elsewhere = processor.document.assetUses(id) != 0;
            statusBar.show(elsewhere ? "This source is only used inside other compositions." : "Not on the timeline yet: press its + or drag it there.", MotionStatusBar::Kind::notice);
            return;
        }
        timelineTabs.setSelectedIndex(0);
        timeline.selectClips(clips);
    };
    assetLibrary.onInsert = [this](motion::Id id) { timeline.insertAsset(id, -1, -1); };
    assetLibrary.liveStatus = [this](motion::Id id) {
        const auto asset = motion::findAsset(processor.document.mainProject().assets, id);
        return asset != nullptr && motion::texture::isSource(asset->extension) ? processor.textureInputs().statusText(id) : asset != nullptr && motion::livesound::isSource(asset->extension) ? processor.soundInputs().statusText(id) : processor.blenderInputs().statusText(id);
    };
    assetLibrary.onBake = [this](motion::Id id) {
        for (const auto& asset : processor.document.mainProject().assets) {
            if (asset->id == id && asset->liveIdentity != nullptr) { showLiveSettings(id); return; }
        }
        const auto& assets = processor.document.project().assets;
        const auto found = motion::findAsset(assets, id);
        if (found == nullptr) { return; }
        // An image or video's settings, or a fractal's depth, are in
        // Properties, with its clips.
        if (MotionSourceSettingsPanel::holds(*found) || found->extension.equalsIgnoreCase(".lsystem")) {
            if (assetLibrary.onSelectUses) { assetLibrary.onSelectUses(id); }
            return;
        }
        if (!found->extension.equalsIgnoreCase(".lua") && !found->extension.equalsIgnoreCase(".txt") && found->extension != motion::timedtext::extension) { return; }
        // One queued behind the editor would open as it is now, and undo what
        // the editor is about to change.
        if (sceneEditorOpen()) { return; }
        preparationRequests.push_back({{}, processor.position.load(), processor.document.generation(), found});
        showNextPreparationSettings();
    };
}

// The Add source menu, under its button.
juce::PopupMenu MotionEditor::addSourceMenu() {
    namespace icons = motion::ui::menu_icons;
    const juce::Component::SafePointer<MotionEditor> owner(this);
    // Each item does its own adding, so search runs the same items.
    const auto acting = [owner](std::function<void(MotionEditor&)> act) {
        return [owner, act = std::move(act)] {
            if (owner != nullptr) { act(*owner); }
        };
    };
    juce::PopupMenu menu;
    const auto item = [&acting](int id, const juce::String& text, juce::Path glyph, std::function<void(MotionEditor&)> act) {
        juce::PopupMenu::Item result(text);
        result.itemID = id;
        result.image = icons::stroked(std::move(glyph), icons::ink());
        result.action = acting(std::move(act));
        return result;
    };
    // A generator, with its picture: in Generate by category, and in Light.
    const auto generatorItem = [&acting](std::size_t index) {
        const auto& definition = motion::generatorDefinitions[index];
        juce::PopupMenu::Item result(juce::String(definition.name.data(), definition.name.size()));
        result.itemID = AddMenuId::firstGenerator + static_cast<int>(index);
        result.image = motion::ui::generatorIcon(definition, icons::ink());
        result.action = acting([index](MotionEditor& editor) { editor.addGenerator(motion::generatorDefinitions[index]); });
        return result;
    };
    // In groups: a file, one drawn or written here, one osci-motion makes,
    // and one from elsewhere (another app, or an example).
    menu.addItem(item(AddMenuId::importFile, "Import source...", icons::glyph::folder(), [](MotionEditor& editor) { editor.chooseSourceFile(); }));
    menu.addSeparator();
    menu.addItem(item(AddMenuId::drawing, "Draw a shape...", icons::glyph::pencil(), [](MotionEditor& editor) { editor.showDrawingEditor(0); }));
    {
        auto typeText = item(AddMenuId::text, "Type text...", icons::glyph::letter(), [](MotionEditor& editor) { editor.showNewTextEditor(); });
        typeText.shortcutKeyDescription = motion::style::shortcutText("T");
        menu.addItem(typeText);
    }
    menu.addItem(item(AddMenuId::newScript, "Write a script...", icons::glyph::braces(), [](MotionEditor& editor) { editor.newScript(); }));
    menu.addSeparator();
    // Sources made from a few numbers, by category, each with its picture.
    juce::PopupMenu generate;
    for (const auto category : {motion::GeneratorCategory::shape, motion::GeneratorCategory::curve, motion::GeneratorCategory::grid, motion::GeneratorCategory::solid}) {
        generate.addSectionHeader(juce::String(motion::generatorCategoryName(category).data()));
        for (std::size_t index = 0; index < motion::generatorDefinitions.size(); ++index) {
            if (motion::generatorDefinitions[index].category == category) { generate.addItem(generatorItem(index)); }
        }
    }
    menu.addSubMenu("Generate", generate, true, icons::stroked(icons::glyph::shapes(), icons::ink()));
    for (std::size_t index = 0; index < motion::generatorDefinitions.size(); ++index) {
        if (motion::generatorDefinitions[index].category == motion::GeneratorCategory::particles) { menu.addItem(generatorItem(index)); }
    }
    // Shapes made from the song.
    juce::PopupMenu music;
    for (std::size_t index = 0; index < motion::generatorDefinitions.size(); ++index) {
        if (motion::generatorDefinitions[index].category == motion::GeneratorCategory::music) { music.addItem(generatorItem(index)); }
    }
    menu.addSubMenu("Music", music, true, icons::filled(icons::fitted(motion::icons::path(motion::icons::Icon::note)), icons::ink()));
    // Lights: what the Scope draws, lit by them.
    juce::PopupMenu lights;
    for (std::size_t index = 0; index < motion::generatorDefinitions.size(); ++index) {
        if (motion::generatorDefinitions[index].category == motion::GeneratorCategory::light) { lights.addItem(generatorItem(index)); }
    }
    // A point light already moving on its own, named for how.
    lights.addSectionHeader("Presets");
    for (std::size_t index = 0; index < motion::lightPresets.size(); ++index) {
        const auto& definition = motion::lightPresetDefinition(motion::lightPresets[index]);
        juce::PopupMenu::Item entry(juce::String(definition.name.data(), definition.name.size()));
        entry.itemID = AddMenuId::firstLightPreset + static_cast<int>(index);
        entry.image = icons::unit(motion::ui::pictures::lightPresetPicture(motion::lightPresets[index]), icons::ink());
        entry.action = acting([index](MotionEditor& editor) { editor.addGenerator(motion::generatorNamed("pointLight"), motion::lightPresets[index]); });
        lights.addItem(std::move(entry));
    }
    menu.addSubMenu("Light", lights, true, icons::stroked(icons::glyph::bulb(), icons::ink()));
    // Mirrors: surfaces that show the rest of the scene.
    juce::PopupMenu mirrors;
    for (std::size_t index = 0; index < motion::mirrorPresets.size(); ++index) {
        const auto& preset = motion::mirrorPresets[index];
        juce::PopupMenu::Item entry(juce::String(preset.name.data(), preset.name.size()));
        entry.itemID = AddMenuId::firstMirror + static_cast<int>(index);
        // Pictured as the Add a mirror panel pictures them.
        entry.image = icons::unit(motion::ui::pictures::ofMirror(preset).lines, icons::ink());
        entry.action = acting([index](MotionEditor& editor) { editor.addMirror(motion::mirrorPresets[index]); });
        mirrors.addItem(std::move(entry));
    }
    menu.addSubMenu("Mirror", mirrors, true, icons::unit(motion::ui::pictures::mirrorBall().lines, icons::ink()));
    menu.addSeparator();
    // What arrives live, never prepared ahead: a camera, the pictures other
    // apps are sharing now, and Blender.
    if (motion::camera::System::current().available()) {
        juce::PopupMenu webcams;
        const auto& cameras = processor.textureInputs().cameras();
        for (std::size_t index = 0; index < cameras.size(); ++index) {
            webcams.addItem(item(AddMenuId::firstWebcam + static_cast<int>(index), cameras[index].name, icons::glyph::webcam(), [camera = cameras[index]](MotionEditor& editor) { editor.addTextureSource({camera.name, {}, camera.id}); }));
        }
        if (cameras.empty()) {
            juce::PopupMenu::Item none("No camera is connected");
            none.isEnabled = false;
            webcams.addItem(std::move(none));
        }
        menu.addSubMenu("Webcam", webcams, true, icons::stroked(icons::glyph::webcam(), icons::ink()));
    }
    {
        juce::PopupMenu sounds;
        const auto& inputs = processor.soundInputs().inputs();
        for (std::size_t index = 0; index < inputs.size(); ++index) {
            sounds.addItem(item(AddMenuId::firstSound + static_cast<int>(index), inputs[index].name, icons::glyph::microphone(), [input = inputs[index]](MotionEditor& editor) { editor.addLiveSound({input.name, input.id}); }));
        }
        if (inputs.empty()) {
            juce::PopupMenu::Item none("No sound input is connected");
            none.isEnabled = false;
            sounds.addItem(std::move(none));
        }
        // And what other apps play.
        if (motion::soundinput::System::current().hearsApps()) {
            sounds.addSeparator();
            auto apps = motion::soundinput::System::current().apps();
            apps.push_back({"Everything playing", motion::soundinput::apps::everything});
            for (std::size_t index = 0; index < apps.size(); ++index) {
                sounds.addItem(item(AddMenuId::firstSound + 500 + static_cast<int>(index), apps[index].name, icons::glyph::screen(), [app = apps[index]](MotionEditor& editor) { editor.addLiveSound({app.name, app.id}); }));
            }
            // One that's open but paused isn't there, which looks like a fault.
            juce::PopupMenu::Item why("Apps are listed while they play");
            why.isEnabled = false;
            sounds.addItem(std::move(why));
        }
        menu.addSubMenu("Live sound", sounds, true, icons::stroked(icons::glyph::microphone(), icons::ink()));
    }
    if (motion::LiveTextureController::available()) {
        juce::PopupMenu pictures;
        const auto senders = motion::LiveTextureController::senders();
        for (std::size_t index = 0; index < senders.size(); ++index) {
            pictures.addItem(item(AddMenuId::firstTexture + static_cast<int>(index), senders[index].describe(), icons::glyph::screen(), [sender = senders[index]](MotionEditor& editor) { editor.addTextureSource(sender); }));
        }
        if (senders.empty()) {
            juce::PopupMenu::Item none("No app is sharing a picture");
            none.isEnabled = false;
            pictures.addItem(std::move(none));
        }
        menu.addSubMenu(motion::texture::technology(), pictures, true, icons::stroked(icons::glyph::screen(), icons::ink()));
    }
    menu.addItem(item(AddMenuId::blenderSource, "Blender", icons::glyph::live(), [](MotionEditor& editor) { editor.addBlenderSource(); }));
    menu.addSeparator();
    // The examples that ship with osci-motion, by kind, each pictured as
    // it draws (a blank space until its picture is made).
    juce::PopupMenu examples;
    int exampleId = AddMenuId::firstExample;
    const std::array<juce::Path, motion::ui::exampleKinds.size()> kindGlyphs {icons::glyph::cube(), icons::glyph::braces(), icons::glyph::play(), icons::glyph::tree(), icons::glyph::letter()};
    for (std::size_t kindIndex = 0; kindIndex < motion::ui::exampleKinds.size(); ++kindIndex) {
        const auto& exampleKind = motion::ui::exampleKinds[kindIndex];
        juce::PopupMenu kind;
        for (const auto& resource : motion::ui::examples::resources(exampleKind)) {
            juce::PopupMenu::Item entry(motion::ui::examples::displayName(resource));
            entry.itemID = exampleId++;
            const auto picture = examplePictures.picture(resource);
            entry.image = picture.has_value() ? icons::picture(*picture) : icons::blank();
            entry.action = acting([resource](MotionEditor& editor) { editor.importExample(resource); });
            kind.addItem(std::move(entry));
        }
        if (kind.getNumItems() > 0) { examples.addSubMenu(exampleKind.title, kind, true, icons::stroked(kindGlyphs[kindIndex], icons::ink())); }
    }
    menu.addSubMenu("Examples", examples, true, icons::stroked(icons::glyph::book(), icons::ink()));
    return menu;
}

void MotionEditor::showAddSourceMenu() {
    auto menu = addSourceMenu();
    menu.setLookAndFeel(&getLookAndFeel());
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&importButton));
}

void MotionEditor::setUpProperties() {
    // Properties' rows and effects' parameters edit alike: what they edit
    // shows in the Graph, at a selected motion-path key when there is one.
    for (auto* editing : {&propertyInspector.editing, &effectStack.editing}) {
        editing->onPropertySelected = [this](motion::Id id, const std::string& property) {
            const auto found = motion::findPropertyTarget(processor.document.project(), id);
            selectCurveTarget(id, property, found.has_value() && found->kind == motion::TargetKind::camera, true);
        };
        editing->onKeyTimeEdited = [this] { composition.retainSelectedKeyAfterEdit(); };
    }
    propertyInspector.editing.selectedKeyTime = [this](motion::Id id) { return composition.selectedKeyContentTime(id); };
    // A clip's effects run on its clock: a key selected on its path is where they key too.
    effectStack.editing.selectedKeyTime = [this](motion::Id) {
        const auto owner = effectStack.effectOwner();
        const auto onClip = owner.has_value() && motion::findClip(processor.document.project(), *owner) != nullptr;
        return onClip ? composition.selectedKeyContentTime(*owner) : std::nullopt;
    };
    effectStack.onModulate = [this](motion::Id id, const std::string& property) { modulate(id, property, false); };
    effectStack.onShowOwner = [this](motion::Id id) { select(id); };
    propertyInspector.onMusicWanted = [this](motion::Id particles) { chooseMusicFor(particles); };
    propertyInspector.onBurstsWait = [this] {
        const juce::Component::SafePointer<MotionEditor> owner(this);
        statusBar.show("Particles can't burst with live sound as it comes in. Record it, and they burst at its hits.", MotionStatusBar::Kind::notice, "Go to Record", [owner] {
            if (owner == nullptr) { return; }
            for (const auto& asset : owner->processor.document.mainProject().assets) {
                if (asset->liveIdentity != nullptr && motion::livesound::isSource(asset->extension)) { return owner->showLiveSettings(asset->id); }
            }
        }, true);
    };
    propertyInspector.onRouteModulator = [this](motion::Id modulator, motion::Id target, std::vector<std::string> properties) {
        const auto result = processor.document.routeModulator(modulator, target, properties);
        if (result.failed()) { statusBar.show(result.getErrorMessage()); return; }
        modulatorLibrary.refresh();
        if (!properties.empty()) { selectCurveTarget(target, properties.front(), selectionIsCamera(), true); }
    };
    propertyInspector.onRoutePreview = [this](std::optional<MotionPropertyInspector::RouteRequest> request) {
        const auto preview = request.has_value() ? processor.document.previewRoute(request->modulator, request->target, request->properties) : std::nullopt;
        previewProject(preview.has_value() ? &*preview : nullptr);
    };
    effectStack.onHeightChanged = [this] { propertyInspector.relayout(); };
    effectStack.onReveal = [this](juce::Component& card) {
        osci::RevealOptions options;
        options.margin = motion::style::padding;
        options.cornerRadius = motion::style::radiusPanel;
        propertyInspector.reveal(card, options);
    };
    // A clip's timing leads its Properties, as layer timing does in other editors.
    inspectorLead.add(compositionSettings, [this] { return compositionSettings.preferredHeight(); });
    inspectorLead.add(clipTimingPanel, [this] { return clipTimingPanel.preferredHeight(); });
    // A live source's state and capture, then an image, video or shared
    // picture's trace, under its timing.
    inspectorLead.add(liveSource, [this] { return liveSource.preferredHeight(); });
    inspectorLead.add(sourceSettings, [this] { return sourceSettings.preferredHeight(); });
    inspectorLead.add(sceneFile, [this] { return sceneFile.preferredHeight(); });
    sceneFile.onUpdate = [this](motion::Id group) { updateScene(group); };
    sceneFile.hasChanged = [this](motion::Id group) { return sceneFileChanged(group); };
    importStrip.onCancel = [this] {
        cancelImports();
        showImportProgress();
    };
    addChildComponent(importStrip);
    inspectorLead.add(modelSize, [this] { return modelSize.preferredHeight(); });
    modelSize.onChange = [this](motion::Id id, bool original) { setModelOriginalSize(id, original); };
    compositionSettings.onError = [this, shown = std::make_shared<juce::String>()](const juce::String& message, const juce::String& action, std::function<void()> act) {
        // Taken back: cleared only if nothing has replaced it.
        if (message.isEmpty()) {
            if (shown->isNotEmpty() && statusBar.text() == *shown) { statusBar.clear(); }
            shown->clear();
            return;
        }
        *shown = message;
        statusBar.show(message, MotionStatusBar::Kind::error, action, std::move(act));
    };
    // Panels in the lead resize it, and Properties lays out again.
    const auto relayoutLead = [this] { inspectorLead.resized(); propertyInspector.relayout(); };
    compositionSettings.onHeightChanged = relayoutLead;
    inspectorLead.add(textAnimation, [this] { return textAnimation.preferredHeight(); });
    propertyInspector.setLead(&inspectorLead, [this] { return inspectorLead.preferredHeight(); });
    clipTimingPanel.onHeightChanged = relayoutLead;
    textAnimation.onHeightChanged = relayoutLead;
    sourceSettings.onHeightChanged = relayoutLead;
    liveSource.onHeightChanged = relayoutLead;
    const auto isTexture = [this](motion::Id id) {
        const auto asset = motion::findAsset(processor.document.mainProject().assets, id);
        return asset != nullptr && motion::texture::isSource(asset->extension);
    };
    const auto isSound = [this](motion::Id id) {
        const auto asset = motion::findAsset(processor.document.mainProject().assets, id);
        return asset != nullptr && motion::livesound::isSource(asset->extension);
    };
    liveSource.onChooseInputs = [this](motion::Id id, juce::Component& anchor) { chooseInputs(id, anchor); };
    liveSource.levelOf = [this](motion::Id id) { return processor.soundInputs().loudest(id); };
    liveSource.statusOf = [this, isTexture](motion::Id id) { return isTexture(id) ? processor.textureInputs().statusText(id) : processor.blenderInputs().connectionText(id); };
    liveSource.captureErrorOf = [this, isTexture](motion::Id id) { return isTexture(id) ? juce::String() : processor.blenderInputs().captureError(id); };
    liveSource.listening = [this](motion::Id id) { return processor.blenderInputs().listening(id); };
    liveSource.capturing = [this](motion::Id id) { return liveCapturing(id); };
    liveSource.onListen = [this](motion::Id id, bool on) {
        const auto result = processor.blenderInputs().listen(id, on);
        if (result.failed()) { statusBar.show(result.getErrorMessage()); }
    };
    liveSource.onRecord = [this](motion::Id id) {
        const auto result = recordLiveCapture(id);
        if (result.failed()) { statusBar.show(result.getErrorMessage()); }
    };
    liveSource.recordsWith = [this](motion::Id id) {
        juce::StringArray names;
        for (const auto each : recordedWith(id)) {
            const auto asset = motion::findAsset(processor.document.mainProject().assets, each);
            if (asset != nullptr) { names.add(asset->name); }
        }
        return names;
    };
    liveSource.onDiscard = [this](motion::Id id) { cancelLiveCapture(id); };
    liveSource.pictureOf = [this](motion::Id id) { return livePicture(id); };
    liveSource.choicesOf = [this](motion::Id id) { return livePictureChoices(id); };
    liveSource.onTurn = [this](motion::Id id, bool on) {
        processor.textureInputs().turn(id, on);
        processor.soundInputs().turn(id, on);
    };
    liveSource.onAllow = [this, isSound](motion::Id id) {
        if (isSound(id)) { processor.soundInputs().showPermissionSettings(id); } else { motion::camera::System::current().showPermissionSettings(); }
    };
    // A new port listens again if the old one did.
    liveSource.onBlenderSettings = [this](motion::Id id, motion::BlenderSourceSettings settings) {
        const auto asset = motion::findAsset(processor.document.mainProject().assets, id);
        if (asset == nullptr) { return; }
        const auto relisten = processor.blenderInputs().listening(id) && asset->blenderSettings.port != settings.port;
        const auto changed = processor.document.setBlenderSource(id, asset->name, settings);
        if (changed.failed()) { statusBar.show(changed.getErrorMessage()); return; }
        const auto listening = relisten ? processor.blenderInputs().listen(id, true) : juce::Result::ok();
        if (listening.failed()) { statusBar.show(listening.getErrorMessage()); }
    };
    sourceSettings.onApply = [this](motion::Id id, motion::RasterSettings settings) { applySourceSettings(id, settings); };
    modelSize.onHeightChanged = relayoutLead;
    sceneFile.onHeightChanged = relayoutLead;
    // A change to the characters prepares the text source again in place.
    textAnimation.onApply = [this](motion::Id id, motion::TextSettings settings) {
        const auto& assets = processor.document.project().assets;
        const auto found = motion::findAsset(assets, id);
        if (found == nullptr) { return; }
        // One preparation at a time: a later change waits for the current one.
        if (!pendingImports.empty()) {
            queuedTextAnimation = QueuedTextAnimation {id, settings, processor.document.generation()};
            return;
        }
        // Only the animation is this section's; the text and its type stay
        // as the source has them now.
        auto merged = found->textSettings;
        merged.animation = settings.animation;
        merged.characterDelay = settings.characterDelay;
        merged.characterDuration = settings.characterDuration;
        merged.hold = settings.hold;
        merged.amount = settings.amount;
        SourceRequest request {{}, processor.position.load(), processor.document.generation(), found};
        request.textSettings = merged;
        beginSourceImport(request);
    };
    // The composition's Canvas field offers presets; Custom... opens the
    // popover that sets any size.
    compositionSettings.onCustomCanvas = [this](juce::Component& anchor) { showCanvasSettings(anchor); };
    // The project's description follows the composition's effects.
    compositionTrail.add(effectStack, [this] { return effectStack.preferredHeight(); });
    compositionTrail.add(compositionSettings.about(), [this] { return compositionSettings.about().preferredHeight(); });
    compositionSettings.about().onHeightChanged = [this] {
        propertyInspector.relayout();
        compositionTrail.resized();
    };
    // The owner's effects follow its properties.
    propertyInspector.setTrail(&effectStack, [this] { return effectStack.preferredHeight(); }, "Effects");
    propertyInspector.onModulate = [this](motion::Id id, const std::string& property) { modulate(id, property, selectionIsCamera()); };
    propertyInspector.onRename = [this](motion::Id id, const juce::String& text) {
        processor.document.tryEdit("Rename camera", [id, name = text.toStdString()](motion::Project& project) {
            for (auto& camera : project.cameras) {
                if (camera.id == id && camera.name != name) { camera.name = name; return true; }
            }
            return false;
        });
    };
    propertyInspector.onShowPopover = [this](std::unique_ptr<juce::Component> content, juce::Component& anchor) { showPopover(std::move(content), getLocalArea(&anchor, anchor.getLocalBounds()), Placement::left); };
}

void MotionEditor::setUpTimeline() {
    timelineDivider.setName("Resize timeline");
    previewDivider.setName("Resize preview panels");
    // Each overlaps the panels' edges either side of the 3 px gutter, so it
    // is above them and easier to grab than the gutter alone.
    for (auto* divider : {&timelineDivider, &previewDivider}) {
        divider->setQuiet(true);
        divider->toFront(false);
    }
    styleTabs(timelineTabs);
    timeline.onEffectAdded = [this](motion::Id owner, motion::Id) { select(owner); };
    timelineTabs.setName("Timeline tabs");
    timelineTabs.addTab("Timeline");
    timelineTabs.addTab("Graph");
    timelineTabs.onSelectionChanged = [this](int index) {
        // Both share the panel height the user chose: switching never moves
        // the Scene or Scope.
        timeline.setVisible(index == 0);
        curveEditor.setVisible(index == 1);
        if (index == 1) { refreshCurveList(); }
        resized();
        // Both are time axes, so the new one only fades: a slide would read
        // as a move in time.
        motion::style::enter(index == 0 ? static_cast<juce::Component&>(timeline) : curveEditor, {});
    };
    timelineDivider.onStart = [this] {
        fractionGlide.reset();
        // From the height it has, which a small window keeps within limits of
        // its own, so that it follows from the first pixel.
        dividerStart = static_cast<double>(timelineBounds.getHeight()) / workspaceHeight;
    };
    timelineDivider.onDrag = [this](int delta) {
        timelineFraction = std::clamp(dividerStart - static_cast<double>(delta) / workspaceHeight, 0.25, 0.65);
        resized();
    };
    timelineDivider.onReset = [this] { glideFraction(timelineFraction, 0.34); };
    previewDivider.onStart = [this] {
        fractionGlide.reset();
        dividerStart = previewFraction;
    };
    previewDivider.onDrag = [this](int delta) {
        previewFraction = std::clamp(dividerStart + static_cast<double>(delta) / previewWidth, 0.25, 0.75);
        resized();
    };
    previewDivider.onReset = [this] { glideFraction(previewFraction, 0.5); };
    timeline.onOpenSource = [this](motion::Id id) { composition.onOpenSource(id); };
    timeline.onOpenLine = [this](motion::Id clip, std::size_t line) {
        const auto& project = processor.document.project();
        const auto* found = motion::findClip(project, clip);
        const auto asset = found != nullptr ? motion::findAsset(project.assets, found->asset) : nullptr;
        if (asset == nullptr || asset->lyrics == nullptr || line >= asset->lyrics->lines.size()) { return; }
        // Being edited already: only the caret goes there.
        const auto editing = [this, &asset] { return !newTextOpen && sceneEditorAs<MotionTextSourceEditor>() != nullptr && textRequest.replacement != nullptr && textRequest.replacement->id == asset->id; };
        const auto start = asset->lyrics->lines[line].start;
        if (!editing()) { composition.onOpenSource(clip); }
        auto* editor = sceneEditorAs<MotionTextSourceEditor>();
        if (editor == nullptr || !editing()) { return; }
        const auto row = motion::timedtext::rowStarting(editor->currentText(), start);
        if (row.has_value()) { editor->showRow(*row); }
    };
    timeline.onEditTempo = [this](double beat, double bpm, std::optional<double> replacing) {
        const auto& changes = processor.document.project().tempoChanges;
        const auto existing = changes != nullptr && replacing.has_value() ? std::find_if(changes->begin(), changes->end(), [&](const auto& change) { return change.beat == *replacing; }) : std::vector<motion::TempoChange>::const_iterator();
        const auto ramped = changes != nullptr && replacing.has_value() && existing != changes->end() && existing->ramp;
        auto panel = std::make_unique<MotionTempoPanel>(beat, bpm, processor.document.project().beatsPerBar, replacing.has_value(), ramped);
        const juce::Component::SafePointer<MotionTempoPanel> tempoPanel(panel.get());
        const auto apply = popoverEdit(panel.get(), [tempoPanel](const juce::String& error) { if (tempoPanel != nullptr) { tempoPanel->setError(error); } });
        panel->onApply = [apply, beat, replacing](double value, bool glide) {
            apply([=](motion::Document& document) { return document.setTempoChange(beat, value, replacing, glide); });
        };
        showPopover(std::move(panel), getLocalArea(&timeline, timeline.rulerAnchor(processor.document.project().tempo().seconds(beat))));
    };
    timeline.onSetLoopEdge = [this](bool start, double time) { setLoopEdgeAt(start, time, true); };
    timeline.onEditMarker = [this](motion::Id id, double time) {
        const auto& project = processor.document.project();
        juce::String name = "Marker";
        if (id == 0) {
            const auto found = std::find_if(project.markers.begin(), project.markers.end(), [time](const auto& marker) { return motion::sameTime(marker.time, time); });
            if (found != project.markers.end()) { id = found->id; }
        }
        if (id != 0) {
            const auto found = std::find_if(project.markers.begin(), project.markers.end(), [id](const auto& marker) { return marker.id == id; });
            if (found == project.markers.end()) { return; }
            name = found->name;
            time = found->time;
        }
        auto panel = std::make_unique<MotionMarkerPanel>(name, time, project.timeGrid(), project.duration, id != 0);
        const juce::Component::SafePointer<MotionMarkerPanel> markerPanel(panel.get());
        const auto apply = popoverEdit(panel.get(), [markerPanel](const juce::String& error) { if (markerPanel != nullptr) { markerPanel->setError(error); } });
        panel->onApply = [apply, id](juce::String name, double time) {
            apply([=](motion::Document& document) { return document.setMarker(id, time, name); });
        };
        showPopover(std::move(panel), getLocalArea(&timeline, timeline.rulerAnchor(time)));
    };
    timeline.onEnterComposition = [this](motion::Id id) { enterComposition(id); };
    timeline.onSelection = [this](motion::Id id) { select(id); };
    timeline.onBlendSelected = [this] { refreshInspector(); };
    blendPanel.onError = [this](const juce::String& message) { statusBar.show(message, MotionStatusBar::Kind::warning); };
    timeline.onAddCamera = [this](double time) { addCamera(time); };
    timeline.onUpdateScene = [this](motion::Id id) { updateScene(id); };
    timeline.onReplaceSceneFile = [this](motion::Id id) { replaceSceneFile(id); };
    timeline.onMakeUnique = [this](motion::Id id) {
        libraryTabs.setSelectedIndex(0);
        const auto& project = processor.document.project();
        const auto* clip = motion::findClip(project, id);
        const auto asset = clip != nullptr ? motion::findAsset(project.assets, clip->asset) : nullptr;
        if (asset == nullptr) { return; }
        SourceRequest request {{}, processor.position.load(), processor.document.generation(), asset};
        request.uniqueClip = id;
        beginSourceImport(std::move(request));
    };
    // Its timing in Properties, gone to as a browser goes to an anchor, ready to type.
    timeline.onTimingRequested = [this](motion::Id id) {
        select(id);
        const juce::Component::SafePointer<MotionEditor> owner(this);
        juce::MessageManager::callAsync([owner] {
            if (owner == nullptr) { return; }
            osci::RevealOptions options;
            options.focus = true;
            // Near the top, with its Timing heading still in view.
            options.align = osci::RevealOptions::Align::start;
            options.margin = 40;
            owner->propertyInspector.reveal(owner->clipTimingPanel.durationField(), options);
        });
    };
    timeline.onLoopSelection = [this] { loopSelection(); };
    // The composition's effects row: Properties shows the composition, its
    // effects scrolled to and marked.
    timeline.onShowCompositionEffects = [this] { showInComposition([this]() -> juce::Component& { return effectStack; }); };
    timeline.canPaste = [this] { return !std::holds_alternative<std::monostate>(clipboard); };
    timeline.onCommand = [this](const juce::String& name) {
        for (const auto& command : commands) {
            if (command.name == name) { command.action(); return; }
        }
    };
    timeline.onRevealSource = [this](motion::Id asset) {
        libraryTabs.setSelectedIndex(0);
        assetLibrary.refresh();
        assetLibrary.revealAsset(asset);
    };
    timeline.onError = [this](const juce::String& message) { statusBar.show(message, MotionStatusBar::Kind::warning); };
    timeline.onNotice = [this](const juce::String& message) { statusBar.show(message, MotionStatusBar::Kind::notice); };
    timeline.chosenSource = [this] { return assetLibrary.chosen(); };
    timeline.onHint = [this](const juce::String& message) { statusBar.show(message, MotionStatusBar::Kind::notice); };
    timeline.onEffectPreview = [this](const std::string& type, std::optional<motion::Id> owner) { previewEffect(type, owner); };
    timeline.onEffectMovePreview = [this](motion::Id effect, std::optional<motion::Id> owner) { previewEffectMove(effect, owner); };
}

void MotionEditor::setUpGraph() {
    graphSide.addAndMakeVisible(routingPanel);
    graphSide.addChildComponent(keyPanel);
    keyPanel.onTime = [this](double time) { curveEditor.setActiveKeyTime(time); };
    keyPanel.onValue = [this](double value) { curveEditor.setActiveKeyValue(value); };
    keyPanel.onInterpolation = [this](motion::Interpolation interpolation) { curveEditor.setSelectedInterpolation(interpolation); };
    // The selection goes with a key as it's moved, and back with it.
    keyPanel.onBegin = [this] {
        curveEditor.rememberSelection();
        processor.document.beginHeld({});
    };
    keyPanel.onEnd = [this] { processor.document.endHeld(); };
    keyPanel.onCancel = [this] {
        processor.document.cancelHeld();
        curveEditor.recallSelection();
    };
    keyPanel.onShape = [this](motion::Interpolation shape, const char* setting, const std::function<void(motion::Keyframe&)>& change) { curveEditor.shapeSelected(shape, setting, change); };
    keyPanel.onEase = [this] { curveEditor.easeSelected(true, true); };
    curveEditor.onSelectionChanged = [this] { refreshKeyPanel(); };
    graphSideViewport.setViewedComponent(&graphSide, false);
    motion::style::fadeScrolling(graphSideViewport);
    routingPanel.onLayoutChanged = [this] { layoutGraphSide(); };
    routingPanel.onError = [this](const juce::String& text) { statusBar.show(text); };
    curveEditor.setVisible(false);
    for (const auto& spec : motion::objectPropertySpecs) { curveProperties.emplace_back(spec.id); }
    curveList.onChoose = [this](const std::string& property) { selectCurveTarget(curveTarget, property, cameraCurve, true); };
    curveList.onShow = [this](const std::string& property, bool show) {
        // Siblings of the edited channel are shown by default, so their eye hides them.
        if (show) { shownCurves.insert(property); hiddenCurves.erase(property); } else { shownCurves.erase(property); hiddenCurves.insert(property); }
        refreshCurveList();
        curveEditor.repaint();
    };
    curveList.onRemoveKeys = [this](const std::string& property) {
        const auto removed = processor.document.removeKeyframes(curveTarget, {property}, processor.position.load(), motion::propertyLabel(processor.document.project(), curveTarget, property).toLowerCase());
        if (removed.failed()) { statusBar.show(removed.getErrorMessage()); }
    };
    curveEditor.onPropertyChosen = [this](const std::string& property) { selectCurveTarget(curveTarget, property, cameraCurve, true); };
    curveEditor.onPreview = [this](const motion::PropertyMap* curves) {
        auto preview = processor.document.project();
        if (curves != nullptr) {
            for (const auto& [name, curve] : *curves) {
                auto* target = motion::findPropertyCurve(preview, curveTarget, name);
                if (target != nullptr) { *target = curve; }
            }
        }
        previewProject(&preview);
    };
}

// A preset's generator reflecting wholly (every preset names one: see MirrorPresets.h).
void MotionEditor::addMirror(const motion::MirrorPreset& preset) {
    addGenerator(*motion::findGenerator(preset.generator), std::nullopt, preset.name, {{"reflects", motion::Curve(100)}});
}

void MotionEditor::setModelOriginalSize(motion::Id asset, bool original) {
    const auto current = motion::findAsset(processor.document.project().assets, asset);
    if (current == nullptr || current->originalSize == original) { return; }
    SourceRequest request;
    request.replacement = current;
    request.generation = processor.document.generation();
    request.originalSize = original;
    beginSourceImport(std::move(request));
}

void MotionEditor::glideFraction(double& fraction, double target) {
    if (osci::reduceMotion()) {
        fractionGlide.reset();
        fraction = target;
        resized();
        return;
    }
    glidingFraction = &fraction;
    glideFrom = fraction;
    glideTo = target;
    glideStart = motion::style::animationClock();
    fractionGlide.emplace(this, [this] {
        static const auto curve = juce::Easings::createCubicBezier(.22f, .8f, .25f, 1.0f);
        const auto t = std::clamp((motion::style::animationClock() - glideStart) / 200.0, 0.0, 1.0);
        *glidingFraction = glideFrom + (glideTo - glideFrom) * curve(static_cast<float>(t));
        resized();
        if (t >= 1.0) { fractionGlide.reset(); }
    });
}
