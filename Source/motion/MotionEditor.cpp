#include "MotionEditor.h"
#include "OutputChannels.h"
#include "ui/BeamOverload.h"
#include "ui/LivePace.h"
#include "ui/MenuIcons.h"
#include "ui/PopoverKeys.h"
#include "ui/StartScreen.h"
#include "../components/AboutComponent.h"
#include "../components/ThirdPartyLicenses.h"
#include <cstdlib>

// How far an export is. A long one is told in tenths, or it would stay on 0%
// long enough to look stuck.
static juce::String exportPercent(const motion::ExportProgress& progress) {
    const auto percent = progress.value() * 100;
    return (progress.frames.load() > 5000 && percent < 100 ? juce::String(percent, 1) : juce::String(juce::roundToInt(percent))) + "%";
}

MotionEditor::MotionEditor(MotionProcessor& ownerProcessor)
    : CommonPluginEditor(ownerProcessor, "osci-motion", "osci-motion", 1440, 900), processor(ownerProcessor), timeline(ownerProcessor), composition(ownerProcessor), assetLibrary(ownerProcessor.document), curveEditor(ownerProcessor), cameraRig(ownerProcessor), clipTimingPanel(ownerProcessor), effectStack(ownerProcessor), routingPanel(ownerProcessor), modulatorLibrary(ownerProcessor), propertyInspector(ownerProcessor) {
    if (juce::JUCEApplicationBase::isStandaloneApp()) {
        // A launch that only renders, from the command line, shows nothing:
        // its window is there for the renderer to draw into, unseen, and the
        // app takes no place in the Dock or switcher.
        auto* holder = juce::StandalonePluginHolder::getInstance();
        if (holder != nullptr) { holder->mayQuit = [this] { return mayQuit(); }; }
        auto* window = juce::TopLevelWindow::getNumTopLevelWindows() > 0 ? dynamic_cast<juce::DocumentWindow*>(juce::TopLevelWindow::getTopLevelWindow(0)) : nullptr;
        if (holder != nullptr && window != nullptr && holder->commandLine.contains("--render-video")) {
            window->setAlpha(0.0f);
#if JUCE_MAC
            juce::Process::setDockIconVisible(false);
#endif
        }
    }
    lookAndFeel.setControlCornerRadius(motion::style::radiusControl);
    motionLookAndFeel.setControlCornerRadius(motion::style::radiusControl);
    setLookAndFeel(&motionLookAndFeel);
    visualiserSettings.setSurfaceColours(osci::Colours::veryDark(), osci::Colours::surface());
    scopePanel.onXYOnly = [this] { offerHatchingForXY(); };
    scopePanel.onHeightChanged = [this] { propertyInspector.relayout(); };
    // The Scope's cog selects the Scope, whose beam and display properties
    // animate in Properties and the Graph like any other; keeping
    // openSettings set also keeps the cog in the strip.
    visualiser.openSettings = [this] { select(processor.document.project().beam.id); };
    visualiser.closeSettings = [] {};
    // The scope's record, settings, popout and full-screen controls live in
    // the Scope panel header rather than on top of the picture.
    visualiserControls = &visualiser.detachControls(*this);
    visualiser.onControlsChanged = [this] { resized(); };
    // The Scope shows the project as it plays: Space plays and pauses that.
    visualiser.setPausable(false);
    // Children in paint order: each draws over those added before it.
    for (auto* header : { &viewportHeader, &outputHeader, &inspectorHeader, &timelineHeader }) {
        addAndMakeVisible(header);
        // Each meets its panel's content, without rounded corners between.
        header->setRoundedFoot(false);
    }
    for (auto* component : std::initializer_list<juce::Component*> { &timeline, &composition, &assetLibrary, &importButton, &playButton, &startButton, &endButton, &timeLabel, &propertyInspector, &curveEditor, &timelineTabs, &timelineDivider, &previewDivider, &messages, &statusBar }) {
        addAndMakeVisible(component);
    }
    addChildComponent(scopeBack);
    addChildComponent(scopeLabel);
    addChildComponent(scopeShared);
    for (const auto& [label, text] : std::initializer_list<std::pair<juce::Label*, const char*>> {{&compositionTitle, "Scene"}, {&outputTitle, "Preview"}}) {
        addAndMakeVisible(label);
        label->setText(text, juce::dontSendNotification);
        label->setFont(motion::style::title());
        label->setBorderSize(juce::BorderSize<int>(0));
    }
    // Tools live inside the Scene, Blender style; the header keeps its title
    // and the view presets.
    addAndMakeVisible(sceneTools);
    addAndMakeVisible(libraryTabs);
    addChildComponent(graphSideViewport);
    addChildComponent(modulatorLibrary);
    addAndMakeVisible(tempoValue);
    // The Scope's tools sit in its header; resized() moves them into the
    // picture when they float (full screen, or a header too narrow).
    addAndMakeVisible(scopeTools);
    visualiser.addChildComponent(scopeTransport);
    visualiser.addChildComponent(scopeTransport.note);
    scopeTransport.watch(visualiser);
    scopeTransport.onStart = [this] { seekAndReveal(0); };
    scopeTransport.onEnd = [this] { seekAndReveal(processor.document.project().lastFrame()); };
    scopeTransport.onPlay = [this] { togglePlayback(); };
    scopeTransport.onSeek = [this](double time) { processor.seek(time); };
    scopeTransport.onSpeedMenu = [this](juce::Component& anchor) { showSpeedMenu(anchor); };
    // Full screen, the transport is the only bar; it ends with the way out.
    scopeTransport.onExit = [this] { setScopeFullScreen(false); };
    // What a problem suggests is done in the editor, so back to it first.
    scopeTransport.note.onAct = [this](const MotionScopeNote::Problem& problem) {
        const auto message = problem.message;
        setScopeFullScreen(false);
        if (message.has_value()) { messages.use(*message); } else { goToRecord(); }
    };
    messages.onRoom = [this] { layoutTimeline(); };
    messages.onFocusLeft = [this] { if (graphShown()) { curveEditor.grabKeyboardFocus(); } else { timeline.grabKeyboardFocus(); } };
    addAndMakeVisible(outputButton);
    addAndMakeVisible(loopButton);
    addAndMakeVisible(speedButton);
    speedButton.setWantsKeyboardFocus(false);
    speedButton.onClick = [this] { showSpeedMenu(speedButton); };
    speedButton.setSpeed(processor.playbackSpeed.load());
    addAndMakeVisible(tapButton);
    removeChildComponent(&undoRedoControls);
    for (auto* button : {&undoButton, &redoButton}) { addAndMakeVisible(*button); }
    addAndMakeVisible(undoDescription);
    undoDescription.setFont(motion::style::caption());
    undoDescription.setColour(juce::Label::textColourId, osci::Colours::textMuted());
    undoDescription.setJustificationType(juce::Justification::centredRight);
    undoDescription.setMinimumHorizontalScale(1.0f);
    undoDescription.onClick = [this] { osci::showUndoHistory(processor.getUndoManager(), false, undoDescription, [this] { refreshUndo(); }); };
    undoButton.onClick = [this] { undoRedoControls.undo(); refreshUndo(); };
    redoButton.onClick = [this] { undoRedoControls.redo(); refreshUndo(); };
    undoButton.onPopupMenu = [this] { osci::showUndoHistory(processor.getUndoManager(), false, undoButton, [this] { refreshUndo(); }); };
    redoButton.onPopupMenu = [this] { osci::showUndoHistory(processor.getUndoManager(), true, redoButton, [this] { refreshUndo(); }); };
    addChildComponent(effectLibrary);
    addChildComponent(curveList);
    setUpMenus();
    setUpCompositionNavigation();
    setUpScene();
    setUpScope();
    setUpTransport();
    setUpLibrary();
    setUpProperties();
    setUpTimeline();
    setUpGraph();
    setUpSearch();
    processor.document.addChangeListener(this);
    auto* holder = juce::StandalonePluginHolder::getInstance();
    if (holder != nullptr) { holder->deviceManager.addChangeListener(this); }
    keepOutputPlayable();
    // The interface size chosen last: the window was saved at it.
    const auto size = static_cast<float>(processor.globalSettings.getDouble("interfaceSize", 1.0));
    if (std::abs(size - 1.0f) > .001f) { setInterfaceSize(size, false); }
    cameraRig.onOrbit = [this](const juce::String& text) { statusBar.show(text); };
    sliderBakes.onBaking = [this](const juce::String& text) { statusBar.showWorking(text); };
    sliderBakes.onBaked = [this](const juce::String& text) { statusBar.show(text); };
    sliderBakes.onFailed = [this](const juce::String& why) { sayBakeFailed(why); };
    // An export asked for while they baked goes ahead once they're done,
    // even when the last one was cancelled rather than finished; it stops
    // there itself if one failed.
    sliderBakes.onIdle = [this] {
        statusBar.doneWorking();
        if (afterSliderBakes == nullptr) { return; }
        auto resume = std::exchange(afterSliderBakes, nullptr);
        const juce::Component::SafePointer<MotionEditor> self(this);
        juce::MessageManager::callAsync([self, resume] { if (self != nullptr) { resume(); } });
    };
    // Beam overloaded: why, and the next rate up to draw it whole.
    // The rates lead to where the beam's frequency is set: the Scope's
    // Frequency, marked there.
    statusBar.onStatisticsClicked = [this] {
        goToForSearch(processor.document.project().beam.id, "the Scope's settings", [](MotionEditor& editor) { editor.revealForSearch(std::string(motion::beamPropertySpecs[motion::beamFrequencyIndex].id), "frequency"); });
    };
    statusBar.onWebcam = [this] {
        auto on = processor.textureInputs().webcamsOn();
        const auto sounds = processor.soundInputs().on();
        on.insert(on.end(), sounds.begin(), sounds.end());
        // The one being recorded, to stop it.
        for (const auto& source : processor.document.mainProject().assets) {
            if (source->liveIdentity != nullptr && liveCapturing(source->id)) { on.insert(on.begin(), source->id); }
        }
        if (!on.empty()) { showLiveSettings(on.front()); }
    };
    watchInputs();
    // A live picture that can't keep up: why, and Record, which doesn't have to.
    statusBar.onPace = [this](juce::Component& mark) {
        auto popover = std::make_unique<motion::ui::LivePacePopover>();
        auto* raw = popover.get();
        raw->onChoose = [this, raw] {
            goToRecord();
            dismissPopover(raw);
        };
        showPopover(std::move(popover), getLocalArea(&statusBar, mark.getBounds()));
    };
    statusBar.onOverload = [this](juce::Component& mark) {
        const auto rate = processor.document.mainProject().sampleRate;
        // Up to the default from below it; past that, twice as fast.
        std::optional<double> higher;
        const auto wanted = rate < motion::Project::defaultSampleRate - .5 ? motion::Project::defaultSampleRate : rate * 2;
        for (const auto candidate : MotionCompositionPanel::sampleRates) {
            if (candidate > wanted - .5) { higher = candidate; break; }
        }
        auto popover = std::make_unique<motion::ui::BeamOverloadPopover>(rate, higher);
        auto* raw = popover.get();
        raw->onChoose = [this, raw](std::optional<double> chosen) {
            if (chosen.has_value() && processor.document.mainProject().sampleRate != *chosen) {
                const auto value = *chosen;
                processor.document.edit("Change the sample rate", [value](motion::Project& project) { project.sampleRate = value; });
                statusBar.show("Sample rate " + motion::style::kilohertz(value));
            }
            dismissPopover(raw);
        };
        showPopover(std::move(popover), getLocalArea(&statusBar, mark.getBounds()));
    };
    sliderBakes.update();
    composition.refresh();
    timeline.refreshTracks();
    refreshInspector();
    startTimerHz(30);
    setResizeLimits(1100, 700, 4096, 2160);
    loadLayout();
    juce::Desktop::getInstance().addFocusChangeListener(this);
    resized();
    // After the command line is read: a file or render opened with it goes
    // straight there.
    juce::MessageManager::callAsync([owner = juce::Component::SafePointer<MotionEditor>(this)] {
        if (owner != nullptr) { owner->atLaunch(); }
    });
}

void MotionEditor::setUpMenus() {
    // File is built when opened (it lists recent projects); the rest are
    // command lists.
    menus.addTopLevelMenu("File");
    menus.onActivated = [this](bool active) { menusActivated(active); };
    menus.customMenuLogic = [this](juce::PopupMenu& menu, int index) {
        if (!indexingMenus) { menuOpened(); }
        if (index == fileMenu) { buildFileMenu(menu); }
        if (index == timingMenuIndex) {
            menu = timingMenu();
            menu.setLookAndFeel(&motionLookAndFeel);
        }
        // Undo and redo name the step and are off with nothing to undo, as
        // the buttons beside the transport are.
        if (index == editMenu) {
            auto& undoManager = processor.getUndoManager();
            const auto undo = undoManager.getUndoDescription(), redo = undoManager.getRedoDescription();
            juce::PopupMenu::Item undoItem(undo.isNotEmpty() ? "Undo " + undo : juce::String("Undo"));
            undoItem.itemID = undoMenuId;
            undoItem.isEnabled = undoManager.canUndo();
            undoItem.shortcutKeyDescription = motion::style::shortcutText("Cmd+Z");
            menu.addItem(undoItem);
            juce::PopupMenu::Item redoItem(redo.isNotEmpty() ? "Redo " + redo : juce::String("Redo"));
            redoItem.itemID = redoMenuId;
            redoItem.isEnabled = undoManager.canRedo();
            redoItem.shortcutKeyDescription = motion::style::shortcutText("Cmd+Shift+Z");
            menu.addItem(redoItem);
        }
    };
    // The window's own settings end View, beside Full screen.
    menus.customMenuAfterLogic = [this](juce::PopupMenu& menu, int index) {
        if (index != viewMenu || !juce::JUCEApplicationBase::isStandaloneApp()) {
            return;
        }
        juce::PopupMenu sizes;
        const auto current = juce::Desktop::getInstance().getGlobalScaleFactor();
        for (std::size_t item = 0; item < interfaceSizes.size(); ++item) {
            sizes.addItem(interfaceSizeMenuId + static_cast<int>(item), juce::String(juce::roundToInt(interfaceSizes[item] * 100)) + "%", true, std::abs(current - interfaceSizes[item]) < .001f);
        }
        menu.addSubMenu("Interface size", sizes);
       #if JUCE_WINDOWS
        // OBS's Window Capture (Automatic or BitBlt) shows Direct2D windows white.
        menu.addItem(softwareRenderingMenuId, "Draw for screen capture (OBS)", true, usesSoftwareRendering());
       #endif
    };
    menus.customMenuSelectedLogic = [this](int id, int index) {
        if (index == viewMenu && id == softwareRenderingMenuId) {
            setSoftwareRendering(!usesSoftwareRendering());
            statusBar.show(usesSoftwareRendering() ? juce::String("Drawn for screen capture: OBS's Window Capture sees all of osci-motion.") : juce::String("Drawn with Direct2D: fastest, but OBS needs its Windows 10 capture method to see it."));
            return true;
        }
        if (index == viewMenu && id >= interfaceSizeMenuId && id < interfaceSizeMenuId + static_cast<int>(interfaceSizes.size())) {
            setInterfaceSize(interfaceSizes[static_cast<std::size_t>(id - interfaceSizeMenuId)], true);
            return true;
        }
        if (index == editMenu && (id == undoMenuId || id == redoMenuId)) {
            if (id == undoMenuId) { undoRedoControls.undo(); } else { undoRedoControls.redo(); }
            refreshUndo();
            return true;
        }
        return (index == fileMenu && fileMenuItemSelected(id)) || (index == timingMenuIndex && applyTiming(id));
    };
    menus.addTopLevelMenu("Edit");
    menus.addTopLevelMenu("Clip");
    menus.addTopLevelMenu("Transport");
    menus.addTopLevelMenu("View");
    menus.addTopLevelMenu("Timing");
    menus.addTopLevelMenu("Help");
    registerCommands();
    // Search heads Help: what to try when something can't be found.
    menus.addMenuItem(helpMenu, "Search...", [this] { openSearch(); }, motion::style::shortcutText("Cmd+F"));
    menus.addMenuItem(helpMenu, "Keyboard shortcuts...", [this] { showShortcuts(); }, motion::style::shortcutText("Cmd+/"));
    menus.addMenuSeparator(helpMenu);
    menus.addMenuItem(helpMenu, "About osci-motion", [this] {
        AboutComponent::Info about;
        about.imageData = BinaryData::motion_logo_png;
        about.imageSize = BinaryData::motion_logo_pngSize;
        about.productName = ProjectInfo::projectName;
        about.companyName = ProjectInfo::companyName;
        about.versionString = ProjectInfo::versionString;
        about.isPremium = true;
        about.betaUpdatesEnabled = osci::UpdateSettings(processor.getProductSlug()).betaUpdatesEnabled();
        about.onBetaUpdatesChanged = [this](bool enabled) {
            osci::UpdateSettings(processor.getProductSlug()).setReleaseTrack(enabled ? osci::ReleaseTrack::Beta : osci::ReleaseTrack::Stable);
            refreshBetaUpdatesButton();
            resized();
        };
        about.websiteUrl = "https://osci-render.com";
        about.onPrivacyAndTerms = [this] { openPrivacyAndTerms(); };
        about.onThirdPartyLicenses = [this] { showOverlay(ThirdPartyLicenses::createOverlay(ProjectInfo::projectName)); };
        showOverlay(AboutComponent::createOverlay(about));
    });
    menus.addMenuItem(helpMenu, "License and updates...", [this] { openLicenseAndUpdates(); });
    // Each shows its file in its folder, to send with a problem.
    menus.beginSubMenu(helpMenu, "Troubleshooting");
    menus.addMenuItem(helpMenu, "Show log file", [this] { processor.applicationFolder.getChildFile(juce::String(JucePlugin_Name) + ".log").revealToUser(); });
    if (juce::JUCEApplicationBase::isStandaloneApp()) {
        menus.addMenuItem(helpMenu, "Show app settings file", [] { CommonAudioProcessor::getAppSettingsFile().revealToUser(); });
    }
    menus.addMenuItem(helpMenu, "Show global settings file", [this] { processor.globalSettings.getFile().revealToUser(); });
    // Searches that found nothing, kept on this computer only.
    menus.addMenuItem(helpMenu, "Show search log", [this] {
        const auto log = searchMissFile(processor);
        if (!log.existsAsFile()) {
            log.create();
        }
        log.revealToUser();
    });
    menus.endSubMenu(helpMenu);
    initialiseMenuBar(menus);
    menuBar.setLookAndFeel(&motionLookAndFeel);
    // Its names are pressed like the bar's other controls, so show the hand.
    menuBar.setMouseCursor(juce::MouseCursor::PointingHandCursor);
}

void MotionEditor::setUpCompositionNavigation() {
    scopeShared.setText("Shared composition", juce::dontSendNotification);
    scopeShared.setFont(motion::style::body());
    scopeShared.setColour(juce::Label::textColourId, osci::Colours::text().withAlpha(0.55f));
    scopeShared.setJustificationType(juce::Justification::centredRight);
    scopeBack.setName("Back to parent composition");
    scopeBack.onClick = [this] { leaveComposition(); };
    scopeLabel.setName("Composition name");
    scopeLabel.setEditable(false, true);
    scopeLabel.setTooltip("Double-click to rename");
    scopeLabel.onEditorShow = [this] { scopeNameGeneration = processor.document.scopeGeneration(); };
    scopeLabel.onTextChange = [this] {
        const auto name = scopeLabel.getText().trim();
        if (processor.document.editingComposition() == 0 || processor.document.scopeGeneration() != scopeNameGeneration || name.isEmpty() || name.length() > 200) { return; }
        processor.document.edit("Rename composition", [name](motion::Project& project) { project.name = name; });
    };
}

void MotionEditor::setUpTransport() {
    // In the status bar, as wide as its routing says.
    outputButton.onWidthChanged = [this] { resized(); };
    refreshOutputChoices();
    outputButton.onClick = [this] { showOutputPanel(); };
    playButton.setTooltip("Play / pause (Space)");
    startButton.setTooltip("Go to start (Home)");
    endButton.setTooltip("Go to end (End)");
    loopButton.setTitle("Loop playback");
    loopButton.setTooltip("Loop playback (L). I and O set the loop at the playhead.");
    loopButton.onClick = [this] { toggleLoop(); };
    addAndMakeVisible(autoKeyButton);
    autoKeyButton.setClickingTogglesState(false);
    autoKeyButton.onColour = motion::style::error().withAlpha(.2f);
    autoKeyButton.setTooltip("Auto-key: off");
    autoKeyButton.onClick = [this] { setAutoKey(!autoKeyButton.getToggleState()); };
    processor.document.onEdited = [this](const motion::Project& before) {
        // What a field asked or refused was about the project as it was.
        motion::ui::FieldNote::withdrawIn(*this);
        editRecorded(before);
    };
    // What was said of an edit no longer holds once it's undone or redone.
    processor.document.onHistoryStep = [this] {
        statusBar.clearNotice();
        messages.clearHints();
        motion::ui::FieldNote::withdrawIn(*this);
    };
    startButton.onClick = [this] { seekAndReveal(0); };
    endButton.onClick = [this] { seekAndReveal(processor.document.project().lastFrame()); };
    timeLabel.setFont(motion::style::mono());
    timeLabel.setJustificationType(juce::Justification::centred);
    tempoValue.setFont(motion::style::body());
    refreshTiming();
    timeLabel.setName("Timeline position");
    timeLabel.setEditable(false, true);
    timeLabel.setColour(juce::Label::backgroundColourId, osci::Colours::surfaceRaised());
    timeLabel.setTooltip("Double-click and type " + motion::style::timeHint());
    timeLabel.onEditorShow = [this] {
        positionEditGrid = processor.document.project().timeGrid();
        positionEditGeneration = processor.document.scopeGeneration();
        positionEditRevision = processor.document.revision();
    };
    timeLabel.take = [this](const juce::String& text) -> std::optional<motion::ui::Remark> {
        const auto& project = processor.document.project();
        if (positionEditGeneration != processor.document.scopeGeneration() || positionEditRevision != processor.document.revision()) { return std::nullopt; }
        const auto requested = positionEditGrid.parsePosition(text.toStdString());
        if (!requested.has_value() || *requested > project.duration) {
            const auto help = positionEditGrid.help(text.toStdString());
            return motion::ui::Remark::refused(!requested.has_value() && !help.empty() ? juce::String(help) : "Type a time from " + juce::String(positionEditGrid.positionLabel(0)) + " to " + juce::String(positionEditGrid.positionLabel(project.duration)));
        }
        seekAndReveal(*requested);
        return std::nullopt;
    };
    timeLabel.onSettled = [this] { timeLabel.setText(juce::String(processor.document.project().timeGrid().positionLabel(processor.position.load())), juce::dontSendNotification); };
    tapButton.setName("Tap tempo");
    tapButton.setTitle("Tap tempo");
    tapButton.setTooltip("Tap on the beat, four times or more, to set the tempo");
    tapButton.setWantsKeyboardFocus(false);
    // Used least in the bar, so it is quiet: text until hovered.
    motion::style::makeQuiet(tapButton);
    tapButton.onClick = [this] { tap(); };
    tempoValue.setName("Project tempo");
    tempoValue.setEditable(false, true);
    tempoValue.setColour(juce::Label::backgroundColourId, osci::Colours::surfaceRaised());
    tempoValue.setJustificationType(juce::Justification::centred);
    tempoValue.setBorderSize({0, 2, 0, 2});
    tempoValue.take = [this](const juce::String& text) -> std::optional<motion::ui::Remark> {
        const auto typed = motion::ui::parseNumber(text, "BPM");
        if (!typed.has_value() || *typed < 1 || *typed > 1000) {
            const juce::String usual("Type a tempo from 1 to 1000 BPM");
            return motion::ui::Remark::refused(typed.has_value() ? usual : motion::ui::typeInstead(text, usual));
        }
        const auto result = processor.document.changeTempo(*typed);
        return result.failed() ? std::optional(motion::ui::Remark::failed(result)) : std::nullopt;
    };
    tempoValue.onSettled = [this] { tempoValue.setText(motion::style::bpm(processor.document.project().bpm), juce::dontSendNotification); };
    playButton.onClick = [this] { togglePlayback(); };
}

MotionEditor::~MotionEditor() {
    // Search's windows take this editor's look, which goes before them.
    searchPopup.reset();
    searchPopupClosing.reset();
    searchNote.reset();
    // An open popover goes first: it may be a window of its own, styled by
    // this editor's look and calling back into it, and it deletes itself
    // only when dismissed.
    if (popover != nullptr) {
        popover->setLookAndFeel(nullptr);
        if (popover->isCurrentlyModal(false)) { popover->exitModalState(0); }
        delete popover.getComponent();
    }
    if (luaPreviewCancel != nullptr) { luaPreviewCancel->store(true); }
    luaPreviews.removeAllJobs(true, 10000);
    processor.document.onEdited = nullptr;
    processor.document.onHistoryStep = nullptr;
    juce::Desktop::getInstance().removeFocusChangeListener(this);
    // Closed as it should be: the session is kept by the app on quitting.
    if (recovery != nullptr) { recovery->finish(); }
    visualiser.setFullScreenCallback(nullptr);
    for (auto* child : getChildren()) { child->removeComponentListener(&dialogStyle); }
    motion::style::unstyleDialogs(*this, dialogStyle.look);
    saveLayout();
    menuBar.setLookAndFeel(nullptr);
    processor.blenderInputs().cancelAllCaptures();
    processor.textureInputs().cancelAllCaptures();
    processor.soundInputs().cancelAllCaptures();
    processor.soundInputs().onLost = processor.soundInputs().onBack = {};
    processor.soundInputs().onReturned = {};
    processor.textureInputs().onLost = processor.textureInputs().onBack = {};
    stopTimer();
    visualiser.openSettings = {};
    visualiser.closeSettings = {};
    visualiser.onControlsChanged = {};
    curveEditor.onPreview = {};
    processor.prepareComposition(processor.document.project());
    processor.document.removeChangeListener(this);
    auto* holder = juce::StandalonePluginHolder::getInstance();
    if (holder != nullptr) {
        holder->deviceManager.removeChangeListener(this);
        holder->mayQuit = nullptr;
    }
    for (const auto& task : pendingImports) { task->cancelled.store(true); }
    if (projectLoad != nullptr) { projectLoad->cancelled.store(true); }
    imports.removeAllJobs(true, -1);
    projectLoads.removeAllJobs(true, -1);
    if (exportState != nullptr) { exportState->cancelled.store(true); }
    exports.removeAllJobs(true, -1);
    menuBar.setModel(nullptr);
    if (popover != nullptr) { popover->removeKeyListener(&popoverKeys); }
    setLookAndFeel(nullptr);
}

void MotionEditor::showPopover(std::unique_ptr<juce::Component> content, juce::Rectangle<int> anchor, Placement placement) {
    auto* panel = content.get();
    motion::style::styleFields(*panel);
    // A window of its own where the Scope's OpenGL view would cover it.
    const auto available = placement == Placement::below ? getLocalBounds().withTop(anchor.getBottom()) : placement == Placement::left ? getLocalBounds().withRight(anchor.getX()) : getLocalBounds();
    // In the editor itself, as everything else it shows.
    auto& box = osci::launchCallOut(std::move(content), *this, anchor, available);
    box.setArrowSize(9.0f);
    if (popover != nullptr) { popover->removeKeyListener(&popoverKeys); }
    popover = &box;
    box.addKeyListener(&popoverKeys);
    // It comes away from its anchor: down when below it, up when above,
    // and so on.
    const auto screenAnchor = localAreaToGlobal(anchor);
    const auto placed = box.getScreenBounds();
    juce::Point<float> from;
    if (placed.getY() >= screenAnchor.getCentreY() && placed.getX() < screenAnchor.getRight() && placed.getRight() > screenAnchor.getX()) {
        from = {0.0f, -4.0f};
    } else if (placed.getBottom() <= screenAnchor.getCentreY() && placed.getX() < screenAnchor.getRight() && placed.getRight() > screenAnchor.getX()) {
        from = {0.0f, 4.0f};
    } else {
        from = {placed.getCentreX() < screenAnchor.getCentreX() ? 4.0f : -4.0f, 0.0f};
    }
    popoverOffset = {};
    box.setAlpha(0.0f);
    popoverEntrance.onFrame = [this, shown = juce::Component::SafePointer<juce::CallOutBox>(&box)] {
        if (shown == nullptr) { return; }
        const auto offset = popoverEntrance.offset();
        shown->setBounds(shown->getBounds() - popoverOffset + offset);
        popoverOffset = offset;
        shown->setAlpha(popoverEntrance.alpha());
    };
    popoverEntrance.reset();
    popoverEntrance.enter(from);
    // Escape in a field closes the popover, as it does anywhere else in it.
    std::vector<juce::TextEditor*> fields;
    for (auto* child : panel->getChildren()) {
        auto* field = dynamic_cast<juce::TextEditor*>(child);
        if (field == nullptr) { continue; }
        fields.push_back(field);
        if (!field->onEscapeKey) { field->onEscapeKey = [panel] { dismissPopover(panel); }; }
    }
    // The first field takes the keyboard, its text selected; without one the
    // popover itself does, so Escape still closes it.
    juce::MessageManager::callAsync([first = juce::Component::SafePointer<juce::TextEditor>(fields.empty() ? nullptr : fields.front()), popover = juce::Component::SafePointer<juce::CallOutBox>(&box)] {
        if (first != nullptr && first->isShowing()) {
            first->grabKeyboardFocus();
            first->selectAll();
        } else if (popover != nullptr) {
            popover->setWantsKeyboardFocus(true);
            popover->grabKeyboardFocus();
        }
    });
}

// A popover's Apply edits after the native event has returned, and only the
// project state the popover opened on (or, as `requirement` allows, the same
// project); otherwise it just closes. A failed edit shows its error in the
// panel (which stays open) or on the message card.
std::function<void(MotionEditor::PopoverEdit)> MotionEditor::popoverEdit(juce::Component* panel, std::function<void(const juce::String&)> showError, Requires requirement) {
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const juce::Component::SafePointer<juce::Component> popover(panel);
    const auto generation = processor.document.generation();
    const auto revision = processor.document.revision();
    return [owner, popover, generation, revision, showError, requirement](PopoverEdit edit) {
        juce::MessageManager::callAsync([owner, popover, generation, revision, showError, requirement, edit] {
            if (owner == nullptr || popover == nullptr) { return; }
            auto& document = owner->processor.document;
            const auto unchanged = document.generation() == generation && (requirement == Requires::sameProject || document.revision() == revision);
            if (unchanged) {
                const auto result = edit(document);
                if (result.failed() && showError) {
                    showError(result.getErrorMessage());
                    return;
                }
                if (result.failed()) { owner->say(Message::hint(result.getErrorMessage())); }
            } else {
                owner->say(Message::hint("The project changed while this was open, so nothing was changed. Try again."));
            }
            dismissPopover(popover.getComponent());
        });
    };
}

void MotionEditor::dismissPopover(juce::Component* content) {
    if (content == nullptr) { return; }
    auto* box = content->findParentComponentOfClass<juce::CallOutBox>();
    if (box != nullptr) { box->dismiss(); }
}

// Full screen, the Scope covers the window with only its transport, which
// ends with Exit full screen; the tool strip waits in the header. The
// visualiser's own full-screen mode would bring back its built-in row.
void MotionEditor::setScopeFullScreen(bool value) {
    if (value == scopeFullScreen) { return; }
    scopeFullScreen = value;
    scopeTransport.setVisible(value);
    if (value) {
        scopeTransport.wake();
    } else {
        scopeTransport.sleep();
    }
    resized();
    messages.setAway(value);
    if (value) { visualiser.grabKeyboardFocus(); }
}

void MotionEditor::showOverlay(std::unique_ptr<osci::OverlayComponent> overlay) {
    closeSearch();
    auto& shown = *overlay;
    shown.setControlLookAndFeel(&dialogStyle.look);
    CommonPluginEditor::showOverlay(std::move(overlay));
    shown.addComponentListener(&dialogStyle);
    motion::style::restyleDialog(shown, dialogStyle.look);
}

void MotionEditor::refreshUndo() {
    auto& undoManager = processor.getUndoManager();
    const auto undo = undoManager.getUndoDescription(), redo = undoManager.getRedoDescription();
    undoButton.setEnabled(undoManager.canUndo());
    redoButton.setEnabled(undoManager.canRedo());
    const auto undoKeys = " (" + motion::style::shortcutText("Cmd+Z") + ")", redoKeys = " (" + motion::style::shortcutText("Cmd+Shift+Z") + ")";
    // Right-click lists the steps, so several go at once.
    const auto history = motion::style::dot() + "right-click for history";
    undoButton.setTooltip((undo.isNotEmpty() ? "Undo " + undo : juce::String("Undo")) + undoKeys + (undoManager.canUndo() ? history : juce::String()));
    redoButton.setTooltip((redo.isNotEmpty() ? "Redo " + redo : juce::String("Redo")) + redoKeys + (undoManager.canRedo() ? history : juce::String()));
    // The slot always says something, so the bar's right end stays put.
    undoDescription.setText(undo.isNotEmpty() ? "Undo " + undo : juce::String("Nothing to undo"), juce::dontSendNotification);
    undoDescription.setMouseCursor(undo.isNotEmpty() ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    undoDescription.setColour(juce::Label::textColourId, undo.isNotEmpty() ? osci::Colours::textMuted() : osci::Colours::textSubtle());
    motion::style::tooltipWhenCut(undoDescription);
}

// Every display frame the playhead glides on at the speed it plays, kept to
// the audio's own position by small corrections, so it moves smoothly at the
// display's rate rather than stepping with the audio's blocks; a seek, a
// loop or a stop puts it straight where the audio is.
void MotionEditor::displayFrame() {
    const auto now = juce::Time::getMillisecondCounterHiRes();
    const auto seconds = (now - lastDisplayFrame) / 1000.0;
    lastDisplayFrame = now;
    const auto heard = processor.shownPosition();
    const auto advance = processor.positionAdvance.load(std::memory_order_relaxed);
    if (advance == 0 || seconds <= 0 || seconds > .25 || std::abs(heard - shownPlayhead) > .25) {
        shownPlayhead = heard;
    } else {
        shownPlayhead += seconds * advance;
        shownPlayhead += (heard - shownPlayhead) * std::min(1.0, seconds * 8);
    }
    timeline.setPlayhead(shownPlayhead);
    if (curveEditor.isVisible()) { curveEditor.setPlayhead(shownPlayhead); }
    if (!timeLabel.isBeingEdited()) { timeLabel.setText(juce::String(processor.document.project().timeGrid().positionLabel(shownPlayhead)), juce::dontSendNotification); }
    // What plays moves in the Scene as often as it can be drawn: a heavy
    // Scene gets a frame when its last one is done, leaving time for the rest.
    if (advance != 0 && now >= sceneDue) {
        composition.repaint();
        sceneDue = now + composition.paintMilliseconds();
    }
    if (scopeFullScreen) {
        const auto& project = processor.document.project();
        const auto grid = project.timeGrid();
        MotionScopeTransport::State state;
        state.position = shownPlayhead;
        state.duration = project.duration;
        state.loopStart = project.loopStart;
        state.loopEnd = project.loopEnd;
        state.looping = project.looping;
        state.playing = processor.playing.load();
        state.speed = processor.playbackSpeed.load();
        state.time = juce::String(grid.positionLabel(state.position));
        state.length = juce::String(grid.positionLabel(project.duration));
        scopeTransport.setState(state);
        scopeTransport.note.setProblem(fullScreenProblem());
    }
}

void MotionEditor::timerCallback() {
    continueCommandLineRender();
    keepRecovery();
    const auto now = juce::Time::getMillisecondCounterHiRes();
    if (now - recentFrameRequested > 2000.0) {
        recentFrameRequested = now;
        const juce::Component::SafePointer<MotionEditor> owner(this);
        // Kept as the session's picture too, so the start screen shows the
        // project as it was left even when it was never saved.
        visualiser.captureFrame([owner](juce::Image frame) {
            if (owner == nullptr || !frame.isValid()) { return; }
            owner->recentFrame = frame;
            // Encoded off the message thread, so it never holds up a drag.
            if (owner->pictureEncoder.getNumJobs() > 0) { return; }
            owner->pictureEncoder.addJob([owner, frame] {
                auto encoded = motion::ProjectSummary::encode(frame);
                juce::MessageManager::callAsync([owner, encoded = std::move(encoded)] {
                    if (owner != nullptr) { owner->processor.picture = encoded; }
                });
            });
        });
    }
    refreshUndo();
    followSearchMiss();
    if (textPreviewDue > 0 && juce::Time::getMillisecondCounterHiRes() >= textPreviewDue) {
        if (newTextOpen) {
            updateNewText();
        } else {
            previewText();
        }
    }
    if (luaPreviewDue > 0 && juce::Time::getMillisecondCounterHiRes() >= luaPreviewDue) { previewLua(); }
    processor.showIdleSeek(processor.document.mainProject().duration);
    auto& previewRate = processor.recordingParameters.frameRate;
    // Keep playback and export cadence aligned within the live renderer's supported range.
    const auto projectFrameRate = static_cast<float>(std::clamp<double>(processor.document.mainProject().frameRate, previewRate.min, previewRate.max));
    if (std::abs(previewRate.getValueUnnormalised() - projectFrameRate) > 0.005f) {
        previewRate.setUnnormalisedValueNotifyingHost(projectFrameRate);
    }
    compositionSettings.setCanvasEnabled(exportState == nullptr);
    {
        using Control = VisualiserComponent::Control;
        // The strip shows what the visualiser is doing, however it started.
        scopeTools.textureOutput.setToggleState(visualiser.isControlOn(Control::textureOutput), juce::dontSendNotification);
        scopeTools.popout.setToggleState(visualiser.isControlOn(Control::popout), juce::dontSendNotification);
        const auto settingsShown = visualiser.hasControl(Control::settings), popoutShown = visualiser.hasControl(Control::popout);
        if (scopeTools.settings.isVisible() != settingsShown || scopeTools.popout.isVisible() != popoutShown) {
            scopeTools.settings.setVisible(settingsShown);
            scopeTools.popout.setVisible(popoutShown);
            resized();
        }
    }
    {
        const auto rate = processor.exportSampleRate();
        const auto beamRate = processor.document.mainProject().beam.frequencyAt(processor.position.load());
        const auto layers = processor.beamLayers.load(std::memory_order_relaxed);
        const auto simplified = processor.beamSimplified.load(std::memory_order_relaxed);
        const auto bake = processor.hiddenLineBake();
        const auto prepared = bake == nullptr || bake->state(bake->frameOf(processor.position.load())) == motion::hidden::Bake::State::done;
        const auto overloading = simplified && prepared && (processor.playing.load() || layers > 0);
        const auto dot = motion::style::dot();
        // A short line of what is out of the ordinary, beside the rates; its
        // tooltip says the rest. The timeline's ruler shows the bake itself.
        const auto rates = motion::style::kilohertz(rate) + dot + motion::style::hertz(beamRate) + " beam";
        juce::StringArray line {rates}, details {rates};
        if (processor.document.project().scope.xyOnly) {
            line.add("XY only");
            details.add("XY only: the Scope has no brightness input, so the beam never blanks");
        }
        if (processor.playing.load() || layers > 0) {
            details.add("Drawing " + juce::String(layers) + (layers == 1 ? " object" : " objects"));
            // Too much to draw in a cycle: its shortest strokes are left out.
            if (overloading) {
                details.add("Simplified to fit: too much to draw in one cycle of the beam, so the shortest strokes are left out (a higher sample rate draws more)");
            }
        }
        // What the frames are baked for, and how many are left: the line only
        // says a bake is on (the ruler shows how far), its tooltip the count.
        juce::StringArray baked;
        if (processor.hidesHiddenLines()) { baked.add("hidden lines removed"); }
        if (processor.lightsFrames()) { baked.add("lit"); }
        if (processor.reflectsFrames()) { baked.add("reflections"); }
        if (processor.restylesFrames()) { baked.add("lines drawn on surfaces"); }
        if (processor.hatchesFrames()) { baked.add("hatched"); }
        if (processor.streamsParticles()) { baked.add("particles"); }
        const auto remaining = processor.hiddenLinesRemaining();
        if (!baked.isEmpty()) {
            if (remaining.has_value()) {
                line.add("baking");
                details.add("Baking " + juce::String(static_cast<juce::int64>(*remaining)) + (*remaining == 1 ? " frame" : " frames") + " (" + baked.joinIntoString(", ") + "), from the playhead on; a frame not yet baked draws every line");
            } else {
                const auto bake = processor.hiddenLineBake();
                details.add((bake != nullptr && bake->full() ? "The frames around the playhead are baked: " : "Every frame baked: ") + baked.joinIntoString(", "));
            }
        }
        const auto& sources = processor.document.mainProject().assets;
        const auto recording = std::any_of(sources.begin(), sources.end(), [this](const auto& source) { return source->liveIdentity != nullptr && liveCapturing(source->id); });
        statusBar.setInputsOn(static_cast<int>(processor.textureInputs().webcamsOn().size()), static_cast<int>(processor.soundInputs().on().size()), recording);
        followInputs();
        statusBar.setLivePace(livePace.update(processor.livePicturesWorkedOut(), juce::Time::getMillisecondCounterHiRes()));
        statusBar.setOverloaded(overloadMark.update(overloading, prepared, juce::Time::getMillisecondCounterHiRes()));
        statusBar.setStatistics(line.joinIntoString(dot), details.joinIntoString("\n"));
    }
    processor.collectPreparedState();
    // The Graph draws a loudness modulator's Result from what playback prepared.
    if (processor.soundtrackLoudnessRevision() != shownLoudnessRevision) {
        shownLoudnessRevision = processor.soundtrackLoudnessRevision();
        if (curveEditor.isVisible()) { curveEditor.repaint(); }
    }
    // Making it worked out how high shapes made from the song stand.
    if (std::exchange(shownPlayingRevision, processor.playingRevision()) != processor.playingRevision()) { composition.soundHeard(); }
    processor.followPlayhead();
    assetLibrary.updateLiveStatus();
    const auto restoreError = processor.takeRestoreError();
    if (restoreError.isNotEmpty()) { say(Message::needsYou(restoreError)); }
    const auto preparationError = processor.getPreparationError();
    if (preparationError != lastPreparationError) {
        lastPreparationError = preparationError;
        if (preparationError.isNotEmpty()) {
            say(Message::needsYou("The latest edit can't play: " + preparationError + " Playing the last valid version.").about("can't play").everywhere()
                .whilst([this, preparationError] { return processor.getPreparationError() == preparationError; }));
        }
    }
    showImportProgress();
    watchSceneFiles();
    // An audio export's progress, on its line in the status bar.
    if (exportState != nullptr && exportTask.isNotEmpty()) {
        statusBar.updateTask(exportState->cancelled.load() ? juce::String("Cancelling the export...") : exportTask + motion::style::dot() + exportPercent(exportState->progress));
    }
    const auto playing = processor.playing.load();
    // Play points the way it will play.
    const auto backwards = processor.playbackSpeed.load() < 0;
    playButton.setIcon(playing ? motion::icons::Icon::pause : backwards ? motion::icons::Icon::playReverse : motion::icons::Icon::play);
    {
        const auto& project = processor.document.project();
        loopButton.setToggleState(project.looping && project.hasLoop(), juce::dontSendNotification);
    }
    if (playButton.getName() != (playing ? "Pause" : "Play")) {
        playButton.setName(playing ? "Pause" : "Play");
        playButton.setTitle(playButton.getName());
    }
    if (timeLabel.isBeingEdited() && (positionEditGeneration != processor.document.scopeGeneration() || positionEditRevision != processor.document.revision())) {
        timeLabel.note.withdraw();
        timeLabel.hideEditor(true);
    }
    if (!tempoValue.isBeingEdited() && !tappedBpm.has_value()) { tempoValue.setText(motion::style::bpm(processor.document.project().bpm), juce::dontSendNotification); }
    // The playhead moves every display frame (displayFrame); a slow full
    // refresh (about 3 Hz) catches anything that changes without an edit or a
    // playhead move. Live Blender capture shows in the Scene, which repaints
    // for it while stopped too.
    const auto position = processor.position.load();
    const auto liveFrames = processor.liveSourcePreview();
    // The snapshot is held, so a new one can never reuse the old address.
    const auto live = liveFrames != lastLiveFrames;
    lastLiveFrames = liveFrames;
    const auto slowTick = ++ticks % 10 == 0;
    const auto moved = position != lastPaintedPosition || playing;
    lastPaintedPosition = position;
    timeline.followPlayhead(position, playing, backwards);
    timeline.updateBake();
    if (curveEditor.isVisible() && timeline.layout().follow) { curveEditor.followPlayhead(position, playing, backwards); }
    if (slowTick) {
        timeline.repaint();
        if (curveEditor.isVisible()) { curveEditor.repaint(); }
    }
    // While playing, displayFrame repaints the Scene.
    if (slowTick || live || (moved && !playing)) { composition.repaint(); }
    // The playhead moves values; the slow tick also refreshes structure.
    if (slowTick) {
        keepEndedCaptures();
        checkMessages();
        refreshInspector();
    } else if (moved) {
        propertyInspector.refreshValues();
        cameraRig.refresh();
    }
    if (moved || slowTick) {
        refreshCameraTools();
        effectStack.updateValues();
    }
}

void MotionEditor::changeListenerCallback(juce::ChangeBroadcaster* source) {
    // The audio device decides which outputs the sound and the beam can use.
    if (source == &processor.document) {
        refreshFromDocument();
    } else {
        refreshOutputChoices();
        keepOutputPlayable();
        if (outputPanel != nullptr) { outputPanel->setDevice(outputDevice(), processor.getRouting()); }
    }
}

void MotionEditor::refreshFromDocument() {
    // Wherever in the project it is now.
    const auto holdsBurst = [this] {
        const auto& project = processor.document.mainProject();
        return motion::findClip(project, shownBurst->clip) != nullptr || std::any_of(project.definitions.begin(), project.definitions.end(), [this](const auto& definition) { return motion::findClip(*definition, shownBurst->clip) != nullptr; });
    };
    if (shownBurst.has_value() && !holdsBurst()) {
        if (!processor.playing.load() && std::abs(processor.position.load() - shownBurst->to) < .01) { processor.seek(shownBurst->from); }
        shownBurst.reset();
    }
    // Search lists the project as it was when it opened: another project
    // closes it; a change (an import finishing) lists it afresh.
    if (searchPopup != nullptr && processor.document.generation() != searchIndexGeneration) {
        closeSearch();
    } else if (searchPopup != nullptr && processor.document.revision() != searchIndexRevision) {
        buildSearchIndex();
        refreshSearch();
    }
    // So does what a field is waiting to have answered.
    if (std::exchange(noteScope, processor.document.scopeGeneration()) != processor.document.scopeGeneration()) { motion::ui::FieldNote::withdrawIn(*this); }
    // What was done, and changes that could be animated, were in the last project.
    if (std::exchange(saidGeneration, processor.document.generation()) != processor.document.generation()) {
        pendingAnimation.clear();
        statusBar.clearNotice();
    }
    checkMessages();
    // A drawing belongs to the project it was started in.
    if (sceneEditor != nullptr && processor.document.generation() != sceneEditorGeneration) { closeSceneEditor(); }
    // So does an export waiting for its Lua sliders.
    if (afterSliderBakes != nullptr && processor.document.generation() != afterSliderBakesGeneration) {
        afterSliderBakes = nullptr;
        statusBar.doneWorking();
    }
    // An undo or a delete can remove what was selected. Undoing an extraction
    // removes the parts it made and selects the clips they came from again.
    if (selection != 0 && !selectionExists()) {
        const auto& project = processor.document.project();
        const auto restorable = !selectionBeforeExtract.empty() && std::all_of(selectionBeforeExtract.begin(), selectionBeforeExtract.end(), [&project](motion::Id id) { return motion::findClip(project, id) != nullptr; });
        if (restorable) {
            timeline.selectClips(selectionBeforeExtract);
        } else {
            select(0);
        }
        selectionBeforeExtract.clear();
    }
    sliderBakes.requestUpdate();
    refreshOutputChoices();
    if (curveList.isVisible()) { refreshCurveList(); }
    if (processor.document.editingComposition() == 0) { scopeHistory.clear(); }
    if (scopeLabel.isBeingEdited() && scopeNameGeneration != processor.document.scopeGeneration()) { scopeLabel.hideEditor(true); }
    if (!scopeLabel.isBeingEdited()) { scopeLabel.setText(processor.document.project().name, juce::dontSendNotification); }
    juce::String parentName = "Main";
    if (!scopeHistory.empty() && scopeHistory.back().scope != 0) {
        const auto parent = motion::findDefinition(processor.document.mainProject(), scopeHistory.back().scope);
        if (parent != nullptr) { parentName = parent->name; }
    }
    scopeBack.setButtonText("Back to " + parentName);
    for (const auto& task : pendingImports) {
        if (task->generation != processor.document.generation()) { task->cancelled.store(true); }
    }
    assetLibrary.refreshIfChanged();
    refreshTiming();
    timeline.refreshTracks();
    curveEditor.refresh();
    composition.refresh();
    refreshInspector();
    refreshCameraTools();
    resized();
    repaint();
}

// Look through follows the selection, the playhead and edits; its tooltip
// says which camera it would look through.
void MotionEditor::refreshCameraTools() {
    // The cog is lit while the Scope's properties are shown.
    scopeTools.settings.setToggleState(selection != 0 && selection == processor.document.project().beam.id, juce::dontSendNotification);
    // A camera has no size or anchor; one aimed by Look at isn't turned by hand.
    for (const auto& [button, tool] : {std::pair {&sceneTools.rotate, MotionTransformTool::rotate}, std::pair {&sceneTools.scale, MotionTransformTool::scale}, std::pair {&sceneTools.anchor, MotionTransformTool::anchor}}) {
        button->setEnabled(composition.toolApplies(tool));
    }
    const auto driven = composition.drivenCamera() != 0;
    sceneTools.lookThrough.setToggleState(driven, juce::dontSendNotification);
    sceneTools.lookThrough.setTooltip(driven ? "Stop looking through the camera (the view goes back to where it was)"
        : selectionIsCamera() ? "Look through the selected camera: moving the view moves it"
        : "Look through the camera on screen at the playhead: moving the view moves it");
}

void MotionEditor::enterComposition(motion::Id id, bool fromLibrary) {
    const auto& project = processor.document.project();
    motion::Id definition = 0;
    double time = 0;
    for (const auto& track : project.tracks) {
        for (const auto& clip : track.clips) {
            if (clip.id != id || clip.composition == 0) { continue; }
            definition = clip.composition;
            const auto clock = clip.timing(project.tempo());
            const auto position = processor.position.load();
            time = clock.localTime(position >= clock.start && position < clock.end() ? position : clock.start);
        }
    }
    if (fromLibrary) {
        for (const auto& source : project.definitions) {
            if (source->id != id) { continue; }
            definition = id;
            time = motion::Document::makeCompositionClip(0, *source, 0).offset;
        }
    }
    if (definition == 0 || definition == processor.document.editingComposition()) { return; }
    ScopeView previous;
    previous.scope = processor.document.editingComposition();
    previous.selection = fromLibrary ? selection : id;
    previous.position = processor.position.load();
    previous.timelineFraction = timelineFraction;
    previous.timelineTab = timelineTabs.getCurrentTabIndex();
    previous.curveTarget = curveTarget;
    previous.property = curvePropertyName;
    previous.cameraCurve = cameraCurve;
    previous.timeline = timeline.viewState();
    previous.preview = composition.viewState();
    previous.graph = curveEditor.viewState();

    composition.setNavigating(false);
    composition.setDrivenCamera(0);
    const auto entered = processor.document.enterComposition(definition);
    if (entered.failed()) { say(Message::hint(entered.getErrorMessage())); return; }
    scopeHistory.push_back(previous);
    statusBar.clearNotice();
    messages.clearHints();
    processor.playing.store(false);
    processor.seek(std::clamp(time, 0.0, processor.document.project().duration));
    composition.restoreView({});
    select(0);
    timeline.scrollToStart();
    timeline.revealTime(time, false);
    timelineTabs.setSelectedIndex(0);
    refreshFromDocument();
}

void MotionEditor::leaveComposition() {
    composition.setDrivenCamera(0);
    ScopeView previous;
    if (!scopeHistory.empty()) { previous = scopeHistory.back(); scopeHistory.pop_back(); }
    auto entered = processor.document.enterComposition(previous.scope);
    if (entered.failed()) { previous = {}; processor.document.enterComposition(0); scopeHistory.clear(); }
    statusBar.clearNotice();
    messages.clearHints();
    processor.playing.store(false);
    processor.seek(previous.position);
    select(previous.selection);
    timelineTabs.setSelectedIndex(previous.timelineTab);
    selectCurveTarget(previous.curveTarget, previous.property, previous.cameraCurve);
    fractionGlide.reset();
    timelineFraction = previous.timelineFraction;
    timeline.restoreView(previous.timeline);
    composition.restoreView(previous.preview);
    curveEditor.restoreView(previous.graph);
    refreshFromDocument();
}

void MotionEditor::select(motion::Id id) {
    if (id != selection) { motion::ui::FieldNote::withdrawIn(*this); }
    selection = id;
    clipTimingPanel.setSelection(id);
    liveSource.setSelection(id);
    sourceSettings.setSelection(id);
    textAnimation.setSelection(id);
    modelSize.setSelection(id);
    sceneFile.setSelection(id);
    // Cameras have no effects, so selecting one shows its Properties.
    const auto camera = selectionIsCamera();
    timeline.setSelection(id);
    timeline.revealSelection();
    composition.setSelection(id);
    // A clip's source is picked in Sources too, scrolled to when out of view;
    // anything else picks none there.
    const auto* clip = motion::findClip(processor.document.project(), id);
    assetLibrary.selectAsset(clip == nullptr ? 0 : clip->asset != 0 ? clip->asset : clip->composition);
    // Looking through, choosing another camera looks through that one.
    if (camera && composition.drivenCamera() != 0 && composition.drivenCamera() != id) {
        composition.setDrivenCamera(id);
    }
    // Look through shows with a camera selected.
    refreshCameraTools();
    selectCurveTarget(id, curvePropertyName, camera);
    refreshInspector();
    resized();
    repaint();
}

void MotionEditor::previewEffect(const std::string& type, std::optional<motion::Id> owner) {
    const auto* definition = motion::effectDefinition(type);
    auto project = processor.document.project();
    auto* effects = owner.has_value() && definition != nullptr ? motion::findEffectOwner(project, *owner) : nullptr;
    if (effects != nullptr) { effects->push_back(motion::makeEffect(PreviewId::effect, *definition)); }
    previewProject(effects != nullptr ? &project : nullptr);
}

void MotionEditor::previewEffectMove(motion::Id effect, std::optional<motion::Id> owner) {
    auto project = processor.document.project();
    const auto moved = owner.has_value() && motion::moveEffect(project, effect, *owner, juce::ModifierKeys::getCurrentModifiers().isAltDown(), PreviewId::effect);
    previewProject(moved ? &project : nullptr);
}

void MotionEditor::previewProject(const motion::Project* project) {
    processor.prepareComposition(project != nullptr ? *project : processor.document.project());
    if (project != nullptr) { composition.preview(*project); } else { composition.refresh(); }
}

void MotionEditor::addEffectTo(const std::string& type, motion::Id owner) {
    const auto* definition = motion::effectDefinition(type);
    const auto* effects = motion::findEffectOwner(processor.document.project(), owner);
    if (definition == nullptr || effects == nullptr || effects->size() >= motion::maximumEffectsPerOwner) { return; }
    const auto effect = motion::makeEffect(processor.document.newId(), *definition);
    processor.document.edit("Add " + juce::String(definition->name), [owner, effect](motion::Project& project) {
        auto* list = motion::findEffectOwner(project, owner);
        if (list != nullptr) { list->push_back(effect); }
    });
    select(owner);
}

void MotionEditor::dragOperationStarted(const juce::DragAndDropTarget::SourceDetails& details) {
    const auto description = details.description.toString();
    // Library effects and effect cards both land on clips, tracks and the Scene.
    const auto effect = description.startsWith("motion-effect:") || description.startsWith("motion-effect-instance:");
    propertyInspector.setModulatorDrag(description.startsWith("motion-modulator:"));
    timeline.setEffectDragActive(effect);
    composition.setEffectDragActive(effect);
    effectStack.setDragActive(description.startsWith("motion-effect:"));
}

// Moves an effect card's effect to another owner (Alt: a copy), and shows
// that owner so the effect is seen where it went.
void MotionEditor::moveEffectTo(motion::Id effect, motion::Id owner, bool copy) {
    const auto* from = motion::findEffectList(processor.document.project(), effect);
    if (from != nullptr && from == motion::findEffectOwner(processor.document.project(), owner) && !copy) { return; }
    const auto result = processor.document.moveEffect(effect, owner, copy);
    if (result.failed()) {
        say(Message::hint(result.getErrorMessage()));
        return;
    }
    select(owner);
}

void MotionEditor::dragOperationEnded(const juce::DragAndDropTarget::SourceDetails&) {
    propertyInspector.setModulatorDrag(false);
    timeline.setEffectDragActive(false);
    composition.setEffectDragActive(false);
    effectStack.setDragActive(false);
}

motion::Id MotionEditor::addCamera(double at, bool fromView) {
    const auto& before = processor.document.project();
    const auto frame = before.frameTime(at);
    // The camera filming there, which the new one takes over from.
    juce::String previous = before.cameras.empty() ? juce::String() : juce::String(before.cameras.front().name);
    for (const auto& cut : before.cameraCuts) {
        if (!cut.contains(frame)) { continue; }
        for (const auto& camera : before.cameras) {
            if (camera.id == cut.camera) { previous = juce::String(camera.name); }
        }
    }
    motion::Id id = 0;
    const auto result = processor.document.addCamera(frame, id, fromView ? composition.viewAsCamera() : motion::PropertyMap {});
    if (result.failed()) {
        say(Message::hint(result.getErrorMessage()));
        return 0;
    }
    select(id);
    // Its cut takes the output over, so say for how long, and how to go
    // back to the camera it replaced.
    const auto& project = processor.document.project();
    const auto cut = std::find_if(project.cameraCuts.begin(), project.cameraCuts.end(), [id](const auto& value) { return value.camera == id; });
    const auto camera = std::find_if(project.cameras.begin(), project.cameras.end(), [id](const auto& value) { return value.id == id; });
    if (cut != project.cameraCuts.end() && camera != project.cameras.end() && previous.isNotEmpty()) {
        const auto grid = project.timeGrid();
        const auto until = cut->end() >= project.duration - 1.0e-9 ? juce::String("the end") : juce::String(grid.positionLabel(cut->end()));
        statusBar.show(juce::String(camera->name) + " films from " + juce::String(grid.positionLabel(cut->start)) + " to " + until + "; right-click the Cameras row to cut back to " + previous + ".");
    }
    return id;
}

void MotionEditor::setLookingThrough(bool on) {
    if (!on) {
        composition.setDrivenCamera(0);
        refreshCameraTools();
        return;
    }
    const auto chosen = selectionIsCamera();
    auto id = chosen ? selection : composition.outputCamera();
    if (id == 0) { id = addCamera(processor.position.load(), true); }
    // A rigged camera is shown as it sees, but moved in Properties.
    const auto blocker = id != 0 ? composition.driveBlocker(id) : juce::String();
    if (blocker.isNotEmpty()) { statusBar.show(blocker + ", so the view follows it; moving the view leaves it."); }
    composition.setDrivenCamera(id, !chosen);
    refreshCameraTools();
}

bool MotionEditor::selectionExists() const {
    const auto& project = processor.document.project();
    const auto isTrack = std::any_of(project.tracks.begin(), project.tracks.end(), [this](const auto& track) { return track.id == selection; });
    return isTrack || motion::findPropertyTarget(project, selection).has_value();
}

bool MotionEditor::selectionIsCamera() const {
    const auto& cameras = processor.document.project().cameras;
    return selection != 0 && std::any_of(cameras.begin(), cameras.end(), [this](const auto& camera) { return camera.id == selection; });
}

void MotionEditor::refreshInspector() {
    propertyInspector.setSelectionCount(std::max<std::size_t>(1, timeline.selectedClipIds().size()));
    clipTimingPanel.refresh();
    liveSource.refresh();
    sourceSettings.refresh();
    textAnimation.refresh();
    modelSize.refresh();
    sceneFile.refresh();
    compositionSettings.setShown(selection == 0);
    compositionSettings.refresh();
    inspectorLead.resized();
    // A blend chosen on the timeline: how one clip becomes the next.
    const auto blend = selection == 0 ? timeline.selectedBlend() : std::nullopt;
    const auto* blendTrack = blend.has_value() ? motion::findClipTrack(processor.document.project(), blend->to) : nullptr;
    // Or one end of a clip, coming out of nothing or going to it.
    const auto fade = selection == 0 && !blend.has_value() ? timeline.selectedFade() : std::nullopt;
    const auto blending = blendTrack != nullptr || fade.has_value();
    if (fade.has_value()) { blendPanel.setEnd(fade->clip, fade->in); } else { blendPanel.setClip(blendTrack != nullptr ? blend->to : 0); }
    // A camera's rig leads its Properties where a clip's timing would. Set
    // once: a panel taken out and put back loses the keyboard.
    const auto camera = selectionIsCamera();
    cameraRig.setCamera(camera ? selection : 0);
    const auto scopeSelected = selection != 0 && selection == processor.document.project().beam.id;
    if (camera) {
        propertyInspector.setLead(&cameraRig, [this] { return cameraRig.preferredHeight(); });
    } else if (blending) {
        propertyInspector.setLead(&blendPanel, [this] { return blendPanel.preferredHeight(); });
    } else if (scopeSelected) {
        propertyInspector.setLead(nullptr, {});
    } else {
        propertyInspector.setLead(&inspectorLead, [this] { return inspectorLead.preferredHeight(); });
    }
    // The Scope has no effects; its fixed options follow its rows instead.
    if (scopeSelected) {
        propertyInspector.setTrail(&scopePanel, [this] { return scopePanel.preferredHeight(); }, {}, true);
    } else if (blending) {
        propertyInspector.setTrail(nullptr, {});
    } else if (selection == 0) {
        // The composition's effects, then the project's description.
        if (effectStack.getParentComponent() != &compositionTrail) { compositionTrail.addChildComponent(effectStack); }
        propertyInspector.setTrail(&compositionTrail, [this] { return compositionTrail.preferredHeight(); }, "Effects");
        compositionTrail.resized();
    } else {
        propertyInspector.setTrail(&effectStack, [this] { return effectStack.preferredHeight(); }, "Effects");
    }
    const auto& project = processor.document.project();
    const auto target = motion::findPropertyTarget(project, selection);
    const bool editable = target.has_value() && target->kind != motion::TargetKind::effect;
    // Effects belong to visual clips, groups, tracks and the composition;
    // with nothing selected Properties shows the composition's.
    std::optional<motion::Id> owner;
    std::optional<std::pair<juce::String, juce::String>> heading;
    const auto track = std::find_if(project.tracks.begin(), project.tracks.end(), [this](const auto& item) { return item.id == selection; });
    if (selection == 0) {
        owner = 0;
        heading = std::pair<juce::String, juce::String>("Composition", juce::String());
    } else if (track != project.tracks.end()) {
        if (track->kind == motion::TrackKind::visual) { owner = selection; }
        heading = std::pair<juce::String, juce::String>(juce::String(track->name), "Track");
    } else if (editable && (target->kind == motion::TargetKind::clip || target->kind == motion::TargetKind::group)) {
        owner = selection;
    }
    if (blendTrack != nullptr) {
        heading = std::pair<juce::String, juce::String>(juce::String(motion::findClip(project, blend->from)->name) + " into " + juce::String(motion::findClip(project, blend->to)->name), blendTrack->kind == motion::TrackKind::visual ? "Blend" : "Crossfade");
        owner.reset();
    } else if (fade.has_value()) {
        heading = std::pair<juce::String, juce::String>(juce::String(motion::findClip(project, fade->clip)->name) + (fade->in ? " comes in" : " goes out"), fade->in ? "Start" : "End");
        owner.reset();
    }
    propertyInspector.setHeading(heading);
    propertyInspector.setTarget(editable ? selection : 0);
    effectStack.setOwner(owner, selection);
}

// Light on an XY-only scope shows only as how slowly each line is drawn,
// which a busy frame has little time to spare for. Hatching shows it by how
// densely lines cover what is lit, which X and Y alone draw well.
bool MotionEditor::hatchingWouldHelp() const {
    const auto& project = processor.document.mainProject();
    if (!project.scope.xyOnly || project.cameras.empty()) { return false; }
    const auto lit = std::any_of(project.tracks.begin(), project.tracks.end(), [&](const auto& track) {
        return std::any_of(track.clips.begin(), track.clips.end(), [&](const auto& clip) {
            const auto asset = motion::findAsset(project.assets, clip.asset);
            const auto* generator = asset != nullptr ? motion::generatorOf(*asset) : nullptr;
            return generator != nullptr && generator->category == motion::GeneratorCategory::light;
        });
    });
    const auto hatches = std::any_of(project.cameras.begin(), project.cameras.end(), [](const auto& camera) {
        const auto found = camera.properties.find("hatching");
        return found != camera.properties.end() && (found->second.animated() || found->second.base > 0);
    });
    return lit && !hatches;
}

void MotionEditor::offerHatchingForXY() {
    if (processor.document.editingComposition() != 0 || !hatchingWouldHelp()) { return; }
    say(Message::offer("On an XY-only scope, light shows only by how slowly each line is drawn. Hatching shows it by how densely lines cover what's lit.").within(0).whilst([this] { return hatchingWouldHelp(); }).drawn(motion::icons::Icon::wave).with("Shade by hatching", [this] {
        processor.document.edit("Shade by hatching", [](motion::Project& project) {
            for (auto& camera : project.cameras) {
                auto found = camera.properties.find("hatching");
                if (found != camera.properties.end() && !found->second.animated()) { found->second.base = 100; }
            }
        });
    }));
}

bool MotionEditor::keyPressed(const juce::KeyPress& key) {
    // While the start screen is up, keys are its alone.
    if (startScreen != nullptr) { return startScreen->handleKey(key); }
    // Behind a sheet (opening a project, a question, settings) the project
    // stays as the sheet found it: its shortcuts wait, and the key stops
    // here rather than reaching the window's shortcuts. A sheet fading out
    // has been answered, so it holds nothing back.
    const auto sheetUp = std::any_of(activeOverlays.begin(), activeOverlays.end(), [](const auto& overlay) { return !overlay->isDismissing(); });
    if (sheetUp) { return true; }
    if (popover != nullptr) { return popoverKeyPressed(key); }
    return runShortcut(key);
}

// What the person needs to see goes on the card. A hint gives way to anything
// waiting there: it is said quietly in the status bar instead.
void MotionEditor::say(Message message) {
    checkMessages();
    if (message.kind == Message::Kind::hint) {
        if (!messages.freeForHint()) {
            if (!statusBar.hasTask()) { statusBar.show(message.text); }
            return;
        }
        message.quick = byKey;
    }
    if (!message.anyProject) {
        message.holds = [this, generation = processor.document.generation(), holds = std::move(message.holds)] { return processor.document.generation() == generation && (holds == nullptr || holds()); };
    }
    messages.say(std::move(message));
}

void MotionEditor::checkMessages() { messages.check(processor.document.editingComposition()); }

void MotionEditor::sayBakeFailed(const juce::String& why) {
    say(Message::failed(why).about("slider bakes").whilst([this] { return sliderBakes.failure().isNotEmpty(); }));
}

std::optional<MotionScopeNote::Problem> MotionEditor::fullScreenProblem() const {
    const auto* first = messages.problem();
    if (first != nullptr) { return MotionScopeNote::Problem {first->message.text, first->message.onAction != nullptr ? first->message.action : juce::String(), first->message.kind == Message::Kind::failed, first->id}; }
    if (statusBar.isLiveSlow()) { return MotionScopeNote::Problem {"Too much to work out live, so it looks choppy.", "Go to Record", false, std::nullopt}; }
    return std::nullopt;
}

bool MotionEditor::popoverKeyPressed(const juce::KeyPress& key) {
    const auto rule = motion::ui::behindPopover(key);
    if (rule == motion::ui::BehindPopover::waits) { return false; }
    if (rule == motion::ui::BehindPopover::closesFirst) {
        // At once, as a click outside it does, so what runs next has the
        // window's keyboard and mouse to itself.
        auto* box = popover.getComponent();
        popover = nullptr;
        if (box != nullptr) {
            box->removeKeyListener(&popoverKeys);
            if (box->isCurrentlyModal(false)) { box->exitModalState(0); }
            box->setVisible(false);
        }
    }
    return runShortcut(key);
}

bool MotionEditor::runShortcut(const juce::KeyPress& key) {
    const juce::ScopedValueSetter<bool> keyed(byKey, true);
    if (scopeFullScreen && key == juce::KeyPress::escapeKey) {
        setScopeFullScreen(false);
        return true;
    }
    for (const auto& command : commands) {
        if (command.key.isValid() && command.key == key) {
            command.action();
            return true;
        }
    }
    // Delete and Backspace delete what is selected wherever the focus is (the
    // Scene, Properties), when the focused view had no use for them.
    const auto code = key.getKeyCode();
    const auto modifiers = key.getModifiers();
    if ((code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey) && !modifiers.isCommandDown() && !modifiers.isCtrlDown() && !modifiers.isAltDown()) {
        // With Shift, clips go as Ripple delete takes them: the gap closes.
        const auto ripple = modifiers.isShiftDown() && !graphShown() && timeline.hasSelectedClips();
        const auto found = std::find_if(commands.begin(), commands.end(), [ripple](const auto& command) { return command.name == (ripple ? "Ripple delete" : "Delete"); });
        if (found != commands.end()) {
            found->action();
            return true;
        }
    }
    return CommonPluginEditor::keyPressed(key);
}

void MotionEditor::selectCurveTarget(motion::Id id, const std::string& property, bool camera, bool chosen) {
    const auto hadTarget = curveTarget != 0;
    const juce::ScopeGuard relayout {[this, hadTarget] { if ((curveTarget != 0) != hadTarget) { resized(); } }};
    curveTarget = id;
    cameraCurve = camera;
    curveProperties.clear();
    const auto* effect = motion::findEffect(processor.document.project(), id);
    const auto parameterless = effect != nullptr && motion::effectDefinition(effect->type) != nullptr && motion::effectDefinition(effect->type)->parameters.empty();
    // Nothing selected, or nothing of it to graph (an effect without parameters).
    const auto nothingToGraph = [this] {
        curveTarget = 0;
        curveEditor.setSelection(0, {});
        routingPanel.setTarget(0, {});
        refreshCurveList();
        layoutGraphSide();
    };
    if (parameterless || !motion::findPropertyTarget(processor.document.project(), id).has_value()) {
        nothingToGraph();
        return;
    }
    const auto target = motion::findPropertyTarget(processor.document.project(), id);
    std::size_t selectedIndex = 0;
    // Everything Properties lists, and those it leaves out until used.
    const auto& document = processor.document;
    for (const auto& listed : motion::propertiesOf(document.project(), id, motion::projectHasLight(document.mainProject()))) {
        if (property == listed.spec.id) { selectedIndex = curveProperties.size(); }
        curveProperties.emplace_back(listed.spec.id);
    }
    if (curveProperties.empty()) {
        nothingToGraph();
        return;
    }
    const auto previousTarget = curveEditor.viewState().target;
    // Opening a new target shows its first animated channel unless one was asked for.
    const auto animated = [&](const std::string& name) {
        const auto* curve = target.has_value() ? target->curve(name) : nullptr;
        return motion::isDriven(processor.document.project(), id, name) || (curve != nullptr && !curve->keyframes().empty());
    };
    if (!chosen && previousTarget != id && !animated(curveProperties[selectedIndex])) {
        const auto found = std::find_if(curveProperties.begin(), curveProperties.end(), animated);
        if (found != curveProperties.end()) { selectedIndex = static_cast<std::size_t>(found - curveProperties.begin()); }
    }
    curvePropertyName = curveProperties[selectedIndex];
    if (previousTarget != id) { shownCurves.clear(); hiddenCurves.clear(); }
    curveEditor.setSelection(id, curvePropertyName);
    routingPanel.setTarget(id, curvePropertyName);
    refreshCurveList();
    layoutGraphSide();
}

// The channel list mirrors the target's properties, marking keyed and driven
// ones; shown channels are drawn behind the edited curve.
void MotionEditor::refreshCurveList() {
    const auto& project = processor.document.project();
    const auto target = motion::findPropertyTarget(project, curveTarget);
    if (!target.has_value()) {
        // Nothing selected: an empty list, like the graph beside it.
        curveList.setOwner({}, {});
        curveList.setChannels({}, {}, shownCurves);
        curveEditor.setContextCurves({});
        return;
    }
    curveList.setOwner(motion::kindName(target->kind), juce::String::fromUTF8(target->name.data(), static_cast<int>(target->name.size())));
    std::vector<MotionCurveList::Channel> channels;
    std::map<std::string, juce::Colour> colours;
    for (const auto& name : curveProperties) {
        MotionCurveList::Channel channel;
        channel.id = name;
        const auto spec = motion::specFor(project, curveTarget, name);
        channel.label = spec.has_value() ? juce::String(spec->label.data(), spec->label.size()) : juce::String(name).replace(".", " ");
        channel.group = spec.has_value() ? juce::String(spec->group.data(), spec->group.size()) : juce::String();
        channel.colour = motion::style::axisColour(spec.has_value() ? spec->axis : std::string_view());
        const auto* curve = target->curve(name);
        channel.keyed = curve != nullptr && !curve->keyframes().empty();
        channel.driven = motion::isDriven(project, curveTarget, name);
        colours[name] = channel.colour;
        channels.push_back(std::move(channel));
    }
    // The edited channel's siblings (its other axes) are drawn and editable
    // unless hidden; other channels are drawn faintly once shown.
    juce::String primaryGroup;
    for (const auto& channel : channels) { if (channel.id == curvePropertyName) { primaryGroup = channel.group; } }
    auto shown = shownCurves;
    shown.insert(curvePropertyName);
    for (const auto& channel : channels) {
        const auto sibling = channel.id != curvePropertyName && primaryGroup.isNotEmpty() && channel.group == primaryGroup;
        if (sibling && !hiddenCurves.contains(channel.id)) { shown.insert(channel.id); }
        if (sibling && hiddenCurves.contains(channel.id)) { shown.erase(channel.id); }
    }
    curveList.setChannels(std::move(channels), curvePropertyName, shown);
    curveEditor.setHiddenCurves(hiddenCurves);
    std::map<std::string, juce::Colour> context;
    for (const auto& name : shownCurves) { if (colours.contains(name)) { context[name] = colours[name]; } }
    curveEditor.setContextCurves(std::move(context));
}

void MotionEditor::refreshKeyPanel() {
    const auto selection = curveEditor.keySelection();
    const auto key = curveEditor.activeKey();
    const auto height = keyPanel.preferredHeight();
    if (selection.count > 0) {
        keyPanel.setTimeGrid(processor.document.project().timeGrid());
        const auto spec = key.has_value() ? motion::specFor(processor.document.project(), curveTarget, key->property) : std::nullopt;
        keyPanel.show(selection.count, selection.present, selection.hops, selection.spring, selection.hop, selection.editable, key.has_value() ? std::optional<std::pair<double, double>>({key->time, key->value}) : std::nullopt, spec.value_or(motion::ui::amountSpec));
    }
    if (keyPanel.isVisible() != (selection.count > 0) || keyPanel.preferredHeight() != height) {
        keyPanel.setVisible(selection.count > 0);
        layoutGraphSide();
    }
}

void MotionEditor::keepOutputPlayable() {
    auto* holder = juce::StandalonePluginHolder::getInstance();
    auto* device = holder != nullptr ? holder->deviceManager.getCurrentAudioDevice() : nullptr;
    if (device == nullptr) { return; }
    // Another device starts from the audio tracks alone, or from what was
    // chosen for it last.
    if (device->getName() != routingDevice) {
        routingDevice = device->getName();
        outputsRefused = 0;
        const auto previous = processor.getRouting();
        const auto saved = savedRouting();
        if (saved.has_value()) {
            processor.setRouting(*saved);
        } else {
            // What the scope itself needs stays, whatever the interface.
            motion::OutputRouting plain;
            plain.flipped = previous.flipped;
            plain.brightnessDelay = previous.brightnessDelay;
            plain.silentWhenPaused = previous.silentWhenPaused;
            processor.setRouting(plain.onActive(device->getActiveOutputChannels()));
        }
        const auto now = processor.getRouting();
        if (now != previous) { statusBar.show("Output on " + routingDevice + ": " + motion::ui::output::summary(now) + "."); }
    }
    const auto routing = processor.getRouting();
    const auto play = [&](int outputs) {
        const auto playable = motion::fitRouting(routing, outputs);
        if (playable == processor.getRouting()) { return; }
        processor.setRouting(playable);
        say(Message::needsYou(device->getName() + " plays " + juce::String(outputs) + " outputs, too few for " + motion::ui::output::summary(routing) + ": now " + motion::ui::output::summary(playable) + ".").about("outputs").everywhere()
            .whilst([this, playable, name = device->getName()] { return routingDevice == name && processor.getRouting() == playable; }));
    };
    play(outputDevice().outputs.size());
    // Asked once for as many outputs: a device that refuses them says it
    // changed each time, which would ask again.
    const auto needed = processor.getRouting().channels();
    if (needed != outputsRefused && openOutputs(processor.getRouting()).failed()) {
        outputsRefused = needed;
        device = holder->deviceManager.getCurrentAudioDevice();
        if (device != nullptr) { play(device->getActiveOutputChannels().findNextClearBit(0)); }
    }
    refreshOutputChoices();
}

// Turns on the interface's outputs up to the last the routing uses, unless
// they already are; at least a pair.
juce::Result MotionEditor::openOutputs(const motion::OutputRouting& routing) {
    auto* holder = juce::StandalonePluginHolder::getInstance();
    auto* device = holder != nullptr ? holder->deviceManager.getCurrentAudioDevice() : nullptr;
    if (device == nullptr) { return routing.channels() > 2 ? juce::Result::fail("More than two outputs need the standalone app's audio device.") : juce::Result::ok(); }
    const auto needed = std::max(routing.channels(), std::min(2, device->getOutputChannelNames().size()));
    if (device->getActiveOutputChannels().findNextClearBit(0) >= needed) { return juce::Result::ok(); }
    return motion::configureOutputOnlyChannels(*holder, needed);
}

void MotionEditor::refreshOutputChoices() {
    outputButton.setRouting(processor.getRouting(), !outputDevice().outputs.isEmpty(), soundtrackClip() != 0);
}

MotionOutputPanel::Device MotionEditor::outputDevice() const {
    auto* holder = juce::StandalonePluginHolder::getInstance();
    auto* device = holder != nullptr ? holder->deviceManager.getCurrentAudioDevice() : nullptr;
    if (device == nullptr) { return {}; }
    // Only the outputs it can play on are offered.
    auto names = device->getOutputChannelNames();
    names.removeRange(MotionProcessor::mostOutputs, names.size());
    return {device->getName(), names, device->getCurrentSampleRate()};
}

void MotionEditor::showOutputPanel(const juce::String& guide) {
    auto panel = std::make_unique<MotionOutputPanel>(processor.getRouting(), outputDevice(), soundtrackClip() != 0);
    auto* raw = panel.get();
    if (guide.isNotEmpty()) { raw->setGuide(guide); }
    outputPanel = raw;
    raw->onChange = [this](motion::OutputRouting routing) { return applyRouting(routing); };
    raw->onPreview = [this](motion::OutputRouting routing) { processor.setRouting(routing); };
    raw->onDone = [raw] { dismissPopover(raw); };
    raw->onAudioSettings = [this, raw] {
        dismissPopover(raw);
        auto* holder = juce::StandalonePluginHolder::getInstance();
        if (holder != nullptr) { holder->showAudioSettingsDialog(); }
    };
    // Above its place in the status bar.
    showPopover(std::move(panel), getLocalArea(&outputButton, outputButton.getLocalBounds()), Placement::best);
}

// The routing chosen last, when the same device is open: another (the
// speakers while the interface is unplugged) plays the audio tracks as usual,
// and the choice waits for its device.
std::optional<motion::OutputRouting> MotionEditor::savedRouting() {
    auto* holder = juce::StandalonePluginHolder::getInstance();
    auto* device = holder != nullptr ? holder->deviceManager.getCurrentAudioDevice() : nullptr;
    auto& settings = processor.globalSettings;
    if (device == nullptr || device->getName() != settings.getString("outputRoutingDevice")) { return std::nullopt; }
    const auto saved = settings.getString("outputSignals");
    if (saved.isNotEmpty()) { return motion::OutputRouting::unpack(static_cast<std::uint64_t>(saved.getLargeIntValue())); }
    // Chosen before signals had outputs of their own, counting only the
    // outputs ticked in Audio Settings.
    const auto old = motion::OutputRouting::fromOldWord(static_cast<std::uint32_t>(settings.getInt("outputRouting", 0)));
    if (!old.has_value()) { return std::nullopt; }
    const auto converted = old->onActive(device->getActiveOutputChannels());
    settings.set("outputSignals", juce::String(static_cast<juce::int64>(converted.pack())));
    settings.remove("outputRouting");
    settings.save();
    return converted;
}

juce::Result MotionEditor::applyRouting(motion::OutputRouting routing) {
    const auto previous = processor.getRouting();
    const auto opened = openOutputs(routing);
    if (opened.failed()) { return opened; }
    processor.setRouting(routing);
    refreshOutputChoices();
    processor.globalSettings.set("outputSignals", juce::String(static_cast<juce::int64>(routing.pack())));
    processor.globalSettings.remove("outputRouting");
    processor.globalSettings.set("outputRoutingDevice", outputDevice().name);
    processor.globalSettings.save();
    // A scope driven by X and Y alone can't show brightness: offer to draw for
    // it, light shown by the beam's time instead; and the other way when the
    // output carries brightness again.
    if (routing.beam != previous.beam || routing.beamOn() != previous.beamOn()) {
        const auto xyOnly = processor.document.project().scope.xyOnly;
        const auto suggest = [this](bool on, const juce::String& why, const juce::String& action, const juce::String& done) {
            // Only while the output and the scope are still at odds.
            const auto stillSo = [this, on] {
                const auto now = processor.getRouting();
                return processor.document.project().scope.xyOnly != on && (on ? now.beamOn() && now.beam == motion::OutputMode::xy : now.beamChannels() > 2);
            };
            say(Message::offer(why).about("brightness").within(processor.document.editingComposition()).whilst(stillSo).drawn(motion::icons::Icon::wave).with(action, [this, on, done] {
                processor.document.edit(on ? "Set the scope to XY only" : "Give the scope brightness", [on](motion::Project& project) { project.scope.xyOnly = on; });
                statusBar.show(done);
                if (on) { offerHatchingForXY(); }
            }));
        };
        if (routing.beamOn() && routing.beam == motion::OutputMode::xy && !xyOnly) {
            suggest(true, "An XY output carries no brightness, so lighting and fades won't show.", "Draw for XY only",
                "Drawing for XY only: brighter parts are drawn more slowly. Scope settings change it back.");
        } else if (routing.beamChannels() > 2 && xyOnly) {
            suggest(false, "This output carries brightness, but the scope is set to XY only.", "Use brightness", "The scope uses brightness again.");
        }
    }
    return juce::Result::ok();
}

// Playback speeds in a menu by `anchor`, as a video player's: each a step
// of < and >.
// The speeds, then Reverse: the way it plays, kept whatever the speed.
void MotionEditor::showSpeedMenu(juce::Component& anchor) {
    juce::PopupMenu menu;
    const auto current = processor.playbackSpeed.load();
    const auto backwards = current < 0;
    for (std::size_t index = 0; index < MotionProcessor::playbackSpeeds.size(); ++index) {
        const auto speed = MotionProcessor::playbackSpeeds[index];
        menu.addItem(static_cast<int>(index) + 1, MotionSpeedChip::text(speed) + (speed == 1.0 ? juce::String("  Normal") : juce::String()), true, speed == std::abs(current));
    }
    menu.addSeparator();
    juce::PopupMenu::Item reverse("Reverse");
    reverse.itemID = reverseMenuId;
    reverse.isTicked = backwards;
    menu.addItem(reverse);
    menu.setLookAndFeel(&motionLookAndFeel);
    const juce::Component::SafePointer<MotionEditor> owner(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&anchor), [owner, current](int result) {
        if (owner == nullptr || result <= 0) { return; }
        if (result == reverseMenuId) {
            owner->setReverse(current > 0);
            return;
        }
        owner->processor.playbackSpeed.store(std::copysign(MotionProcessor::playbackSpeeds[static_cast<std::size_t>(result - 1)], current));
        owner->refreshSpeed();
    });
}

void MotionEditor::changeSpeed(int steps) {
    const auto& speeds = MotionProcessor::playbackSpeeds;
    const auto current = processor.playbackSpeed.load();
    const auto size = std::abs(current);
    auto index = static_cast<int>(std::distance(speeds.begin(), std::min_element(speeds.begin(), speeds.end(), [size](double a, double b) { return std::abs(a - size) < std::abs(b - size); })));
    index = std::clamp(index + steps, 0, static_cast<int>(speeds.size()) - 1);
    processor.playbackSpeed.store(std::copysign(speeds[static_cast<std::size_t>(index)], current));
    refreshSpeed();
}

void MotionEditor::setReverse(bool backwards) {
    reversingOnce = false;
    const auto current = processor.playbackSpeed.load();
    processor.playbackSpeed.store(std::copysign(std::abs(current), backwards ? -1.0 : 1.0));
    refreshSpeed();
    statusBar.show(backwards ? juce::String("Reverse on: playback runs backwards until you turn Reverse off in the speed menu.") : juce::String("Reverse off: playback runs forwards."));
}

// Plays backwards from where it is, this once (the speed menu's Reverse
// stays as it was); again, or Space, pauses and turns it forwards again.
void MotionEditor::playBackwards() {
    const auto backwards = processor.playbackSpeed.load() < 0;
    if (processor.playing.load() && backwards) {
        togglePlayback();
        return;
    }
    if (!backwards) {
        processor.playbackSpeed.store(-std::abs(processor.playbackSpeed.load()));
        reversingOnce = true;
        speedButton.setSpeed(processor.playbackSpeed.load());
    }
    if (!processor.playing.load()) { togglePlayback(); }
}

void MotionEditor::refreshSpeed() {
    const auto speed = processor.playbackSpeed.load();
    const auto text = MotionSpeedChip::text(speed);
    speedButton.setSpeed(speed);
    juce::String said;
    if (speed == 1.0) {
        said = "Back to normal speed.";
    } else if (std::abs(speed) != 1.0) {
        said = "Speed " + text + ": < and > change it; exports always play forwards at normal speed.";
    }
    if (said.isNotEmpty()) { statusBar.show(said); }
    repaint();
}

// Everything drawn larger or smaller. Chosen from the menu, the window keeps
// its size on screen and holds more or less; at launch it opens as it was.
void MotionEditor::setInterfaceSize(float scale, bool keepWindowSize) {
    if (!juce::JUCEApplicationBase::isStandaloneApp() || !std::isfinite(scale)) { return; }
    scale = std::clamp(scale, interfaceSizes.front(), interfaceSizes.back());
    auto& desktop = juce::Desktop::getInstance();
    const auto previous = desktop.getGlobalScaleFactor();
    processor.globalSettings.set("interfaceSize", static_cast<double>(scale));
    processor.globalSettings.save();
    if (std::abs(previous - scale) < .001f) { return; }
    auto* window = getTopLevelComponent();
    const auto bounds = window != nullptr ? window->getBounds() : juce::Rectangle<int>();
    desktop.setGlobalScaleFactor(scale);
    if (keepWindowSize && window != nullptr && !bounds.isEmpty()) {
        const auto ratio = previous / scale;
        window->setBounds(juce::Rectangle<int>(juce::roundToInt(bounds.getWidth() * ratio), juce::roundToInt(bounds.getHeight() * ratio)).withCentre(bounds.getCentre() * ratio));
    }
    if (keepWindowSize) { statusBar.show("Interface at " + juce::String(juce::roundToInt(scale * 100)) + "%."); }
}

// Selects the composition, then goes to what `part` names in its
// Properties and marks it, once Properties shows it.
void MotionEditor::showInComposition(std::function<juce::Component&()> part) {
    select(0);
    const juce::Component::SafePointer<MotionEditor> owner(this);
    juce::MessageManager::callAsync([owner, part = std::move(part)] {
        if (owner == nullptr || !part().isShowing()) { return; }
        osci::RevealOptions options;
        options.margin = motion::style::padding;
        owner->propertyInspector.reveal(part(), options);
    });
}
