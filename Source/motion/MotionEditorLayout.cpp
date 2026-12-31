#include "MotionEditor.h"

// Where the panels go, and remember going: the window laid out, painted and
// its layout saved and restored.

// The workspace layout is a per-user preference, not part of a project.
void MotionEditor::loadLayout() {
    auto& settings = processor.globalSettings;
    timelineFraction = std::clamp(settings.getDouble("motion.layout.timeline", timelineFraction), 0.25, 0.65);
    previewFraction = std::clamp(settings.getDouble("motion.layout.preview", previewFraction), 0.25, 0.75);
    const MotionTimelineView::Layout defaults;
    timeline.setLayout({settings.getInt("motion.layout.names", defaults.namesWidth), settings.getInt("motion.layout.trackHeight", defaults.trackHeight), settings.getBool("motion.layout.follow", defaults.follow)});
    timeline.onDefaultTrackHeight = [this](int) { saveLayout(); };
    timeline.refreshTracks();
}

void MotionEditor::saveLayout() {
    auto& settings = processor.globalSettings;
    settings.set("motion.layout.timeline", timelineFraction);
    settings.set("motion.layout.preview", previewFraction);
    const auto layout = timeline.layout();
    settings.set("motion.layout.names", layout.namesWidth);
    settings.set("motion.layout.trackHeight", layout.trackHeight);
    settings.set("motion.layout.follow", layout.follow);
    settings.save();
}

void MotionEditor::resized() {
    CommonPluginEditor::resized();
    // One gutter between all panels; the dividers sit in theirs.
    constexpr auto gutter = osci::PanelHeader::panelGap;
    auto area = getLocalBounds().reduced(3);
    auto top = area.removeFromTop(30);
    // Menus keep their natural width; search sits in the middle of the row,
    // clear of them and of Output, undo and redo at its end.
    int menuWidth = 0;
    const auto names = static_cast<juce::MenuBarModel&>(menus).getMenuBarNames();
    for (int index = 0; index < names.size(); ++index) { menuWidth += menuBar.getLookAndFeel().getMenuBarItemWidth(menuBar, index, names[index]); }
    // The step undo would take back, written out only where there is room to
    // spare (its tooltip has it otherwise), in a slot that never moves search.
    const auto described = getWidth() >= 1680;
    {
        auto undo = top.removeFromRight(described ? 56 + 180 : 56);
        redoButton.setBounds(undo.removeFromRight(28).reduced(1, 3));
        undoButton.setBounds(undo.removeFromRight(28).reduced(1, 3));
        undoDescription.setVisible(described);
        // One line, shortened at its end when long (its tooltip has it whole).
        const auto line = undo.withTrimmedRight(4);
        undoDescription.setBounds(line.withSizeKeepingCentre(line.getWidth(), 16));
        motion::style::tooltipWhenCut(undoDescription);
    }
    top.removeFromRight(12);
    constexpr int searchGap = 24, widestSearch = 760, narrowestSearch = 480;
    // Where the project plays, by undo at the end of the bar: routing set
    // once, but never hidden.
    {
        // Its name goes before search would be too narrow to read.
        const auto labelled = top.getWidth() - menuWidth - searchGap - narrowestSearch - 12 >= outputButton.idealWidth();
        outputButton.setLabelled(labelled);
        const auto width = std::clamp(outputButton.idealWidth(labelled), 96, 380);
        outputButton.setBounds(top.removeFromRight(width).withSizeKeepingCentre(width, motion::style::controlHeight));
        top.removeFromRight(12);
    }
    // Search: centred on the window, as wide as reads well, moved and
    // narrowed only as far as the menus and Output need.
    {
        const auto room = top.withTrimmedLeft(menuWidth + searchGap);
        const auto width = std::min(room.getWidth(), widestSearch);
        const auto x = std::clamp(getWidth() / 2 - width / 2, room.getX(), room.getRight() - width);
        searchField.setBounds(juce::Rectangle<int>(x, room.getY(), width, room.getHeight()).withSizeKeepingCentre(width, motion::style::controlHeight));
    }
    menuBar.setBounds(top.withWidth(menuWidth));
    area.removeFromTop(gutter);
    auto statusArea = area.removeFromBottom(20);
    // Clear of the window's corner.
    statusArea.removeFromRight(6);
    statusBar.setBounds(statusArea);
    area.removeFromBottom(2);
    if (importStrip.isVisible()) {
        importStrip.setBounds(area.removeFromBottom(MotionImportStrip::height).withTrimmedLeft(4).withTrimmedRight(4));
        area.removeFromBottom(4);
    }
    workspaceHeight = area.getHeight();
    timelineArea = area.removeFromBottom(std::clamp(juce::roundToInt(workspaceHeight * timelineFraction), 240, workspaceHeight - 370));
    auto header = timelineArea.withHeight(30);
    timelineHeader.setBounds(header);
    timelineTabs.setBounds(header.removeFromLeft(timelineTabs.preferredWidth()));
    // The transport follows the tabs, past a rule: it plays what the
    // timeline and the graph show.
    header.removeFromLeft(12);
    transportRule = juce::Rectangle<int>(header.getX(), header.getCentreY() - 8, 1, 16);
    header.removeFromLeft(12);
    startButton.setBounds(header.removeFromLeft(28).reduced(1, 3));
    playButton.setBounds(header.removeFromLeft(32).reduced(1, 3));
    endButton.setBounds(header.removeFromLeft(28).reduced(1, 3));
    speedButton.setBounds(header.removeFromLeft(36).reduced(1, 4));
    loopButton.setBounds(header.removeFromLeft(28).reduced(1, 3));
    // Auto-key is an editing mode, not playback: a gap sets it apart.
    header.removeFromLeft(8);
    autoKeyButton.setBounds(header.removeFromLeft(28).reduced(1, 3));
    header.removeFromLeft(8);
    timeLabel.setBounds(header.removeFromLeft(118).reduced(0, 4));
    header.removeFromLeft(8);
    tempoValue.setBounds(header.removeFromLeft(64).reduced(0, 4));
    tapButton.setBounds(header.removeFromLeft(38).reduced(1, 4));
    layoutTimeline();
    // Each divider reaches 2 px into the panels either side, for an easier grab.
    timelineDivider.setBounds(area.removeFromBottom(gutter).expanded(0, 2));
    // Side panels widen on large windows; the preview keeps the rest.
    const auto extra = std::max(0, getWidth() - 1440);
    // Wide enough for its three tabs (Sources, Effects, Modulators) side by side.
    libraryBounds = area.removeFromLeft(std::clamp(205 + extra / 10, 205, 280));
    auto library = libraryBounds;
    libraryTabs.setBounds(library.removeFromTop(30));
    effectLibrary.setBounds(library.reduced(4, 0));
    modulatorLibrary.setBounds(library);
    importButton.setBounds(library.removeFromTop(40).reduced(8, 0).withTrimmedTop(6).withTrimmedBottom(4));
    assetLibrary.setBounds(library.reduced(4, 0));
    area.removeFromLeft(gutter);
    inspectorBounds = area.removeFromRight(std::clamp(300 + extra * 3 / 20, 300, 420));
    // Properties names what it edits in the header it covers.
    inspectorHeader.setBounds(inspectorBounds.withHeight(30));
    propertyInspector.setBounds(inspectorBounds);
    area.removeFromRight(gutter);
    previewWidth = area.getWidth();
    auto editing = area.removeFromLeft(juce::roundToInt((previewWidth - gutter) * previewFraction));
    previewDivider.setBounds(area.removeFromLeft(gutter).expanded(2, 0));
    auto output = area;
    outputHeader.setBounds(output.removeFromTop(30));
    output.removeFromTop(1);
    visualiser.setBounds(output);
    // The header has the title at its left; at its right the tools, then
    // what remains of the visualiser's own bar (the recording stopwatch, an
    // ffmpeg download). The title gives way first; on a Scope narrower still
    // the tools float in its picture.
    {
        const auto controlsHere = visualiserControls != nullptr && visualiserControls->getParentComponent() == this;
        const auto controlsWidth = controlsHere ? visualiser.controlsPreferredWidth() : 0;
        auto bar = outputHeader.getBounds().reduced(4, 0);
        const auto docked = !scopeFullScreen && bar.getWidth() >= scopeTools.extent() + (controlsHere ? controlsWidth + 4 : 0);
        scopeTools.setDocked(docked);
        // Floating, inside the Scope: over an OpenGL view on Windows nothing
        // else would show.
        auto& host = docked ? static_cast<juce::Component&>(*this) : static_cast<juce::Component&>(visualiser);
        if (scopeTools.getParentComponent() != &host) { host.addChildComponent(scopeTools); }
        // Full screen, the transport is the only bar.
        scopeTools.setVisible(!scopeFullScreen);
        if (controlsHere) {
            const auto width = std::min(controlsWidth, std::max(0, bar.getWidth()));
            visualiserControls->setBounds(bar.removeFromRight(width).withSizeKeepingCentre(width, 24));
            visualiserControls->toFront(false);
            bar.removeFromRight(4);
        }
        if (docked) {
            scopeTools.setBounds(bar.removeFromRight(scopeTools.extent()));
        } else {
            // 8 px in from the Scope's top right, as the Scene's strip is from its top left.
            scopeTools.setBounds(output.getWidth() - 8 - scopeTools.preferredWidth(), 8, scopeTools.preferredWidth(), scopeTools.preferredHeight());
        }
        const auto titled = bar.getWidth() >= 68;
        outputTitle.setVisible(titled);
        outputTitle.setBounds(outputHeader.getBounds().reduced(8, 3).withWidth(60));
    }
    viewportBounds = editing;
    viewportHeader.setBounds(editing.removeFromTop(30));
    auto viewControls = viewportHeader.getBounds().reduced(8, 3);
    compositionTitle.setVisible(viewControls.getWidth() >= 160);
    if (compositionTitle.isVisible()) { compositionTitle.setBounds(viewControls.removeFromLeft(100)); }
    // The tool strip floats at the Scene's top left.
    const auto room = editing.getHeight() - 20;
    sceneTools.setCompact(room < sceneTools.fullHeight());
    sceneTools.setVisible(room >= sceneTools.preferredHeight());
    sceneTools.place({editing.getX() + 8, editing.getY() + 9});
    composition.setBounds(editing);
    composition.setCoveredLeft(sceneTools.isVisible() ? sceneTools.restingRight() - composition.getX() : 0);
    sceneTools.toFront(false);
    // The ways of picking parts open beside the parts tool while it is on.
    partPickTools.setShown(sceneTools.isVisible() && composition.inPartMode());
    placePartPick();
    // A drawing or text being edited takes over the Scene.
    if (sceneEditor != nullptr) {
        sceneEditor->setBounds(viewportBounds);
        for (auto* component : std::initializer_list<juce::Component*> {&composition, &sceneTools, &compositionTitle, &viewportHeader}) { component->setVisible(false); }
        partPickTools.hideNow();
    }
    // Full screen, the Scope covers everything with its transport along the
    // foot (the tool strip is hidden); the recording stopwatch, which stays,
    // sits at the top right.
    if (scopeFullScreen) {
        visualiser.setBounds(getLocalBounds());
        visualiser.toFront(false);
        // The transport along the foot, as wide as reads well.
        const auto transportWidth = std::min(720, getWidth() - 32);
        scopeTransport.setBounds((getWidth() - transportWidth) / 2, getHeight() - 16 - MotionScopeTransport::preferredHeight, transportWidth, MotionScopeTransport::preferredHeight);
        scopeTransport.toFront(false);
        scopeTransport.note.sitOn(scopeTransport.getBounds(), getWidth() - 32);
        scopeTransport.note.toFront(false);
        if (visualiserControls != nullptr && visualiserControls->getParentComponent() == this) {
            const auto width = visualiser.controlsPreferredWidth();
            visualiserControls->setBounds(getWidth() - 8 - width, 8, width, 24);
            visualiserControls->toFront(false);
        }
    }
}

// The timeline, or the Graph, under its tabs: a message takes its room from the
// foot of it, so nothing else moves.
void MotionEditor::layoutTimeline() {
    timelineBounds = timelineArea.withTrimmedBottom(messages.room());
    messages.setBounds(timelineBounds.getX(), timelineBounds.getBottom(), timelineBounds.getWidth(), messages.room() + motion::ui::MessageCard::below);
    auto timeline = timelineBounds.withTrimmedTop(osci::PanelHeader::height);
    const bool nested = processor.document.editingComposition() != 0;
    scopeBack.setVisible(nested);
    scopeLabel.setVisible(nested);
    scopeShared.setVisible(nested);
    if (nested) {
        // Inset like the tool row below it.
        auto breadcrumb = timeline.removeFromTop(28).reduced(motion::style::padding, 2);
        scopeBack.setBounds(breadcrumb.removeFromLeft(scopeBack.getBestWidthForHeight(24) + 16));
        breadcrumb.removeFromLeft(motion::style::padding);
        scopeShared.setBounds(breadcrumb.removeFromRight(140));
        scopeLabel.setBounds(breadcrumb);
    }
    this->timeline.setBounds(timeline.withTrimmedTop(3));
    auto graph = timeline.withTrimmedTop(3);
    // The three columns stay put with or without a target, so the frame never jumps.
    curveList.setVisible(graphShown());
    curveList.setBounds(graph.removeFromLeft(std::clamp(graph.getWidth() / 7, 150, 210)));
    graph.removeFromLeft(2);
    graphSideViewport.setVisible(graphShown());
    graphSideViewport.setBounds(graph.removeFromRight(std::clamp(graph.getWidth() / 4, 230, 285)));
    layoutGraphSide();
    graph.removeFromRight(2);
    curveEditor.setBounds(graph);
    repaint(timelineArea.withTop(timelineArea.getBottom() - motion::ui::MessageCard::height - 8));
}

void MotionEditor::paintOverChildren(juce::Graphics& graphics) {
    if (scopeFullScreen) { return; }
    // Every panel has the same rounded corners, whatever its content paints.
    const auto scope = outputHeader.getBounds().getUnion(visualiser.getBounds());
    juce::Graphics::ScopedSaveState state(graphics);
    // Dialogs sit above the panels, so the corners stay off them; one over
    // the window's blurred picture covers it all (the picture has them).
    for (const auto& overlay : activeOverlays) {
        const auto covered = !overlay->lightweight && !overlay->isDismissing() ? overlay->getBounds() : overlay->getPanelBounds() + overlay->getPosition();
        graphics.excludeClipRegion(covered);
    }
    graphics.setColour(osci::Colours::veryDark());
    // What sits under a panel's header is rounded at its top as well as its
    // foot: the Preview's picture, the libraries and Properties.
    const auto underHeader = [](juce::Rectangle<int> panel) { return panel.withTrimmedTop(osci::PanelHeader::height); };
    for (const auto& panel : {libraryBounds, viewportBounds, scope, visualiser.getBounds(), underHeader(libraryBounds), inspectorBounds, underHeader(inspectorBounds), timelineBounds}) {
        if (panel.isEmpty()) { continue; }
        juce::Path corners;
        corners.addRectangle(panel.toFloat());
        corners.addRoundedRectangle(panel.toFloat(), motion::style::radiusPanel);
        corners.setUsingNonZeroWinding(false);
        graphics.fillPath(corners);
    }
    // Under the Timeline's tabs, on its dark ground, each part is rounded all
    // round: the timeline, or the Graph's lists and its plot between them.
    {
        const auto parts = graphShown() ? std::vector<juce::Rectangle<int>> {curveList.getBounds(), curveEditor.getBounds(), graphSideViewport.getBounds()} : std::vector<juce::Rectangle<int>> {timeline.getBounds()};
        for (const auto& side : parts) {
            juce::Path corners;
            corners.addRectangle(side.toFloat());
            corners.addRoundedRectangle(side.toFloat(), motion::style::radiusPanel);
            corners.setUsingNonZeroWinding(false);
            graphics.fillPath(corners);
        }
    }
    // Over the timeline's header, which paints its own background.
    graphics.setColour(motion::style::hairline());
    graphics.fillRect(transportRule);
    if (findActiveOverlay<osci::OverlayComponent>() != nullptr) { return; }
    const auto panel = focusedPanel();
    if (!panel.isEmpty()) {
        // Which panel the keyboard acts on, quietly: an outline, not a frame.
        graphics.setColour(motion::style::accent().withAlpha(.22f));
        graphics.drawRoundedRectangle(panel.toFloat().reduced(.5f), motion::style::radiusPanel, 1.0f);
    }
}

juce::Rectangle<int> MotionEditor::focusedPanel() const {
    const auto* focused = juce::Component::getCurrentlyFocusedComponent();
    if (focused == nullptr) { return {}; }
    const auto within = [focused](const juce::Component& component) { return &component == focused || component.isParentOf(focused); };
    if (within(timeline) || within(curveEditor) || within(curveList) || within(graphSideViewport)) { return timelineBounds; }
    if (within(composition) || within(sceneTools) || within(partPickTools)) { return viewportBounds; }
    if (within(assetLibrary) || within(effectLibrary) || within(modulatorLibrary)) { return libraryBounds; }
    if (within(propertyInspector) || within(clipTimingPanel)) { return inspectorBounds; }
    return {};
}

void MotionEditor::paint(juce::Graphics& graphics) {
    graphics.fillAll(osci::Colours::veryDark());
    for (const auto& panel : {libraryBounds, viewportBounds, inspectorBounds, timelineBounds}) {
        motion::style::fillPanel(graphics, panel);
    }
    // The Timeline's ground is dark from its tabs down, so no lighter strip
    // runs between them and the timeline or the Graph.
    graphics.setColour(osci::Colours::veryDark());
    graphics.fillRect(timelineBounds.withTrimmedTop(osci::PanelHeader::height));
}

// The column fills the side, the selected key above Routing; it scrolls
// only when its content is taller.
// The ways of picking parts sit just past the Scene's tool strip, level with
// the parts tool, following its edge as it widens and staying in front of it.
void MotionEditor::placePartPick() {
    partPickTools.setBounds(sceneTools.currentRight() + 4, sceneTools.getY() + sceneTools.parts.getY() - motion::icons::ToolStrip::inset, partPickTools.preferredWidth(), partPickTools.preferredHeight());
    partPickTools.toFront(false);
}

void MotionEditor::layoutGraphSide() {
    const auto keyHeight = keyPanel.isVisible() ? keyPanel.preferredHeight() + 1 : 0;
    const auto shown = graphSideViewport.getHeight();
    auto width = graphSideViewport.getWidth();
    const auto lay = [&] {
        keyPanel.setBounds(0, 0, width, std::max(0, keyHeight - 1));
        routingPanel.setBounds(0, keyHeight, width, routingPanel.preferredHeight());
        return graphSideUnfold.room(width);
    };
    auto room = lay();
    if (routingPanel.getBottom() + room > shown) {
        width -= graphSideViewport.getScrollBarThickness();
        room = lay();
    }
    routingPanel.setSize(width, std::max(routingPanel.getHeight(), shown - keyHeight - room));
    graphSide.setSize(width, routingPanel.getBottom() + room);
    graphSideUnfold.settle();
}
