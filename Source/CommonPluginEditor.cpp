#include "CommonPluginProcessor.h"
#include "JucewrightAutomation.h"
#include "CommonPluginEditor.h"
#include "components/OfflineRenderOverlay.h"
#include "components/OverlayDialogHelpers.h"
#include "components/RecordingSettingsOverlay.h"
#include "logging/WorkflowLogger.h"
#include "parser/FileFormatRegistry.h"
#include <osci_standalone/osci_standalone.h>

#if OSCI_PREMIUM
#include "visualiser/OfflineAudioToVideoRenderer.h"
#endif

namespace {
#if OSCI_PREMIUM
const auto& offlineRenderLog = osci::WorkflowLoggers::offlineAudioToVideo;
#endif
// Full screen is kept on the standalone window, which outlives an editor that
// Create New Project replaces.
constexpr const char* fullScreenProperty = "osciFullScreen";
#if JUCE_WINDOWS
constexpr const char* windowedBoundsProperty = "osciWindowedBounds";
#endif
}

CommonPluginEditor::CommonPluginEditor(CommonAudioProcessor& p, juce::String appName, juce::String projectFileType, int defaultWidth, int defaultHeight)
    : AudioProcessorEditor(&p), audioProcessor(p), defaultEditorWidth(defaultWidth), defaultEditorHeight(defaultHeight), appName(appName), projectFileType(projectFileType) {
#if JUCE_LINUX
    // use OpenGL on Linux for much better performance. The default on Mac is CoreGraphics, and on Window is Direct2D which is much faster.
    openGlContext.attachTo(*getTopLevelComponent());
#endif

    setLookAndFeel(&lookAndFeel);

    addAndMakeVisible(menuBar);
    addAndMakeVisible(undoRedoControls);
    addAndMakeVisible(betaUpdatesButton);
    addAndMakeVisible(updatePrompt);
    updatePrompt.setVisible(false);
    betaUpdatesButton.setColour(juce::TextButton::buttonColourId, juce::Colour::fromRGB(0xf2, 0xc9, 0x4c));
    betaUpdatesButton.setColour(juce::TextButton::buttonOnColourId, juce::Colour::fromRGB(0xff, 0xd9, 0x68));
    betaUpdatesButton.setColour(juce::TextButton::textColourOffId, osci::Colours::veryDark());
    betaUpdatesButton.setColour(juce::TextButton::textColourOnId, osci::Colours::veryDark());
    betaUpdatesButton.setTooltip("Beta updates are enabled. Click to manage.");
    betaUpdatesButton.onClick = [this] { openLicenseAndUpdates(); };
    updatePrompt.onLicenseRequired = [this] { openLicenseAndUpdates(); };
    refreshBetaUpdatesButton();
#if !OSCI_PREMIUM
    showPremiumSplashScreenGlobal = [safeThis = juce::Component::SafePointer<CommonPluginEditor>(this)]() {
        if (safeThis) safeThis->showPremiumSplashScreen();
    };
#endif

    if (juce::JUCEApplicationBase::isStandaloneApp()) {
        if (juce::TopLevelWindow::getNumTopLevelWindows() > 0) {
            juce::TopLevelWindow* w = juce::TopLevelWindow::getTopLevelWindow(0);
            juce::DocumentWindow* dw = dynamic_cast<juce::DocumentWindow*>(w);
            if (dw != nullptr) {
                dw->setBackgroundColour(osci::Colours::veryDark());
                dw->setColour(juce::ResizableWindow::backgroundColourId, osci::Colours::veryDark());
                dw->setTitleBarButtonsRequired(juce::DocumentWindow::allButtons, false);
                dw->setUsingNativeTitleBar(true);
                // Configure the backing surface before the visualiser is shown.
                if (FramePresenter::usesNativeSurface()) {
                    dw->setOpaque(false);
                }
            }
        }

        juce::StandalonePluginHolder* standalone = juce::StandalonePluginHolder::getInstance();
        if (standalone != nullptr) {
            standalone->getMuteInputValue().setValue(false);
            juce::Component::SafePointer<CommonPluginEditor> safeThis(this);
            standalone->commandLineCallback = [safeThis](const juce::String& commandLine) {
                if (safeThis != nullptr) {
                    safeThis->handleCommandLine(commandLine);
                }
            };
            const auto initialCommandLine = standalone->commandLine;
            if (initialCommandLine.isNotEmpty()) {
                juce::MessageManager::callAsync([safeThis, initialCommandLine] {
                    if (safeThis != nullptr) {
                        safeThis->handleCommandLine(initialCommandLine);
                    }
                });
            }
            standalone->showAudioSettingsOverlay = [safeThis] {
                if (safeThis == nullptr) {
                    return false;
                }

                safeThis->openAudioSettings();
                return true;
            };
        }
    }

    addAndMakeVisible(visualiser);

    int width = std::any_cast<int>(audioProcessor.getProperty("appWidth", defaultWidth));
    int height = std::any_cast<int>(audioProcessor.getProperty("appHeight", defaultHeight));

    visualiserSettings.setLookAndFeel(&getLookAndFeel());
    visualiserSettings.setSizeToFitWidth(550);
    visualiserSettings.setColour(juce::ResizableWindow::backgroundColourId, osci::Colours::dark());

    recordingSettings.setLookAndFeel(&getLookAndFeel());
    recordingSettings.setSize(430, 430);

    menuBar.toFront(true);

    setSize(width, height);
    setResizable(true, true);
    setResizeLimits(250, 250, 999999, 999999);

    tooltipWindow->setMillisecondsBeforeTipAppears(500);
    tooltipWindow->setLookAndFeel(&lookAndFeel);

    // What the app restored as it started is no edit.
    audioProcessor.projectEdited = false;
    updateTitle();

    // On startup (especially standalone state restore), the editor may not yet be attached to a
    // top-level window when updateTitle() is first called. Refresh once the message loop runs.
    juce::Component::SafePointer<CommonPluginEditor> safeThis(this);
    juce::MessageManager::callAsync([safeThis] {
        if (safeThis != nullptr)
            safeThis->updateTitle();
    });

    // Enable keyboard focus so F11 key works immediately
    setWantsKeyboardFocus(true);

    updatePrompt.showPendingInstallStatusIfNeeded();
    const juce::Component::SafePointer<CommonPluginEditor> legalOwner(this);
    const auto legalConfig = osci::makeProductUpdateConfig();
    juce::MessageManager::callAsync([legalOwner, legalConfig] {
        if (legalOwner == nullptr) { return; }
        osci::LegalOverlay::ensure(*legalOwner, osci::LegalState::documentsFor(legalConfig.productSlug, legalConfig.currentVersion), [legalOwner, legalConfig] {
            if (legalOwner == nullptr) { return; }
            legalOwner->audioProcessor.legalNoticePending.store(false);
            legalOwner->updatePrompt.scheduleInitialCheck();
        }, legalConfig.productSlug, legalConfig.currentVersion);
    });
}

bool CommonPluginEditor::usesSoftwareRendering() const {
    return audioProcessor.globalSettings.getBool("softwareRendering", false);
}

void CommonPluginEditor::setSoftwareRendering(bool software) {
    audioProcessor.globalSettings.set("softwareRendering", software);
    audioProcessor.globalSettings.save();
    applyRenderingEngine();
}

void CommonPluginEditor::applyRenderingEngine() {
#if JUCE_WINDOWS
    auto* peer = getPeer();
    if (peer != nullptr) {
        const auto engines = peer->getAvailableRenderingEngines();
        const auto wanted = engines.indexOf(usesSoftwareRendering() ? "Software Renderer" : "Direct2D");
        if (wanted >= 0 && peer->getCurrentRenderingEngine() != wanted) {
            peer->setCurrentRenderingEngine(wanted);
            // The new renderer starts from a blank surface: draw all of it.
            peer->getComponent().repaint();
        }
    }
#endif
}

void CommonPluginEditor::parentHierarchyChanged()
{
    // Refresh the title when the editor is attached/detached.
    updateTitle();
#if JUCE_WINDOWS
    // The renderer chosen in View, once the window has one to set.
    if (juce::JUCEApplicationBase::isStandaloneApp() && getPeer() != nullptr && usesSoftwareRendering()) {
        juce::Component::SafePointer<CommonPluginEditor> safe(this);
        juce::MessageManager::callAsync([safe] { if (safe != nullptr) { safe->applyRenderingEngine(); } });
    }
#endif

    if (getPeer() != nullptr) {
        // Register as KeyListener on the top-level component so that
        // shortcuts are received even when no child component has focus
        // (the top-level component is the fallback key target in JUCE).
        auto* tl = getTopLevelComponent();
        if (tl != nullptr && tl != topLevelKeyTarget) {
            if (topLevelKeyTarget != nullptr)
                topLevelKeyTarget->removeKeyListener(this);
            tl->addKeyListener(this);
            topLevelKeyTarget = tl;
        }

        // Grab keyboard focus so that shortcuts are received immediately.
        juce::Component::SafePointer<CommonPluginEditor> safeThis(this);
        juce::MessageManager::callAsync([safeThis] {
            if (safeThis != nullptr && safeThis->getPeer() != nullptr)
                safeThis->grabKeyboardFocus();
        });
    }
}

void CommonPluginEditor::handleCommandLine(const juce::String& commandLine) {
    juce::Logger::writeToLog("External file open request: " + commandLine);
    auto paths = juce::StringArray::fromTokens(commandLine, " ", "\"");
    paths.removeEmptyStrings();
    for (auto path : paths) {
        path = path.trim().unquoted();
        // A name typed in a terminal is found from where that is.
        const auto file = juce::File::getCurrentWorkingDirectory().getChildFile(path);
        if (!file.existsAsFile()) {
            osci::showOverlayMessage(*this, "Invalid Command Line", "File not found: " + path);
        } else if (!openFile(file)) {
            osci::showOverlayMessage(*this, "Invalid Command Line", "Invalid file type: " + file.getFullPathName());
        }
    }
}

bool CommonPluginEditor::openFile(const juce::File& file) {
    if (file.hasFileExtension(projectFileType)) {
        openProject(file);
        return true;
    }
    return openSourceFile(file);
}

void CommonPluginEditor::resized() {
    audioProcessor.setProperty("appWidth", getWidth());
    audioProcessor.setProperty("appHeight", getHeight());

    const int promptWidth = juce::jmin(updatePrompt.getPreferredWidth(), getWidth() - 28);
    if (promptWidth > 340) {
        updatePrompt.setBounds(updatePromptArea(promptWidth, updatePrompt.getPreferredHeight()));
    } else {
        updatePrompt.setBounds({});
    }

    if (!activeOverlays.empty()) {
        for (auto& overlay : activeOverlays) {
            overlay->setBounds(getLocalBounds());
            overlay->toFront(false);
        }
    } else {
        updatePrompt.toFront(false);
    }
}

void CommonPluginEditor::refreshBetaUpdatesButton() {
    betaUpdatesEnabled = osci::UpdateSettings(audioProcessor.getProductSlug()).betaUpdatesEnabled();
    betaUpdatesButton.setVisible(betaUpdatesEnabled);
}

void CommonPluginEditor::layoutBetaUpdatesButton(juce::Rectangle<int>& topBar) {
    betaUpdatesButton.setVisible(betaUpdatesEnabled);
    if (!betaUpdatesEnabled) {
        return;
    }

    const auto width = juce::jmin(118, topBar.getWidth());
    betaUpdatesButton.setBounds(topBar.removeFromRight(width).reduced(2, 2));
    betaUpdatesButton.toFront(false);
}

void CommonPluginEditor::showOverlay(std::unique_ptr<osci::OverlayComponent> overlay) {
    if (!overlay->lightweight && !visualiserWasVisibleBeforeOverlay.has_value()) {
        visualiser.cancelOverlayFadeIn();
        visualiserWasVisibleBeforeOverlay = visualiser.isVisible();
        visualiser.setVisible(false);
    }

    if (!overlay->lightweight && !overlay->hasCapturedBackdrop()) {
        overlay->captureBackdropFrom(*this);
    }

    auto* ptr = overlay.get();
    auto previousDismissCallback = std::move(overlay->onDismissRequested);
    overlay->onDismissRequested = [this, ptr, previousDismissCallback = std::move(previousDismissCallback)]() mutable {
        dismissOverlay(ptr, std::move(previousDismissCallback));
    };
    overlay->setBounds(getLocalBounds());
    addAndMakeVisible(*overlay);
    overlay->toFront(true);
    activeOverlays.push_back(std::move(overlay));
    resized();
}

void CommonPluginEditor::dismissOverlay(osci::OverlayComponent* overlay,
                                        std::function<void()> beforeVisualiserRestore) {
    const juce::Component::SafePointer<CommonPluginEditor> safeThis(this);
    std::unique_ptr<osci::OverlayComponent> removedOverlay;
    for (auto it = activeOverlays.begin(); it != activeOverlays.end(); ++it) {
        if (it->get() == overlay) {
            removeChildComponent(overlay);
            removedOverlay = std::move(*it);
            activeOverlays.erase(it);
            break;
        }
    }

    if (beforeVisualiserRestore != nullptr) {
        beforeVisualiserRestore();
    }

    removedOverlay.reset();

    if (safeThis == nullptr) {
        return;
    }

    // Dismissal callbacks can open another overlay (for example, a render error).
    const bool anyHeavy = std::any_of(activeOverlays.begin(), activeOverlays.end(), [](const auto& active) {
        return !active->lightweight;
    });
    const bool restoreVisualiser = !anyHeavy && visualiserWasVisibleBeforeOverlay.value_or(false);
    if (!anyHeavy) {
        visualiserWasVisibleBeforeOverlay.reset();
    }
    if (restoreVisualiser) {
        visualiser.prepareOverlayFadeIn();
        visualiser.setVisible(true);
    }

    resized();

    if (restoreVisualiser) {
        visualiser.fadeInAfterOverlay();
    }
}

void CommonPluginEditor::initialiseMenuBar(juce::MenuBarModel& menuBarModel) {
    menuBar.setModel(&menuBarModel);
}

CommonPluginEditor::~CommonPluginEditor() {
#if !OSCI_PREMIUM
    showPremiumSplashScreenGlobal = nullptr;
#endif
    juce::StandalonePluginHolder* standalone = juce::StandalonePluginHolder::getInstance();
    if (standalone != nullptr) {
        standalone->showAudioSettingsOverlay = nullptr;
    }

    if (topLevelKeyTarget != nullptr)
        topLevelKeyTarget->removeKeyListener(this);

    if (audioProcessor.haltRecording != nullptr) {
        audioProcessor.haltRecording();
    }

    // Destroy offline render content (joining its worker) before restoring
    // processor output or releasing visualiser/editor dependencies.
    activeOverlays.clear();

    if (offlineRenderPreviousActiveState.has_value()) {
        audioProcessor.setOfflineRenderActive(*offlineRenderPreviousActiveState);
        offlineRenderPreviousActiveState.reset();
    }

    if (&tooltipWindow->getLookAndFeel() == &lookAndFeel) {
        tooltipWindow->setLookAndFeel(nullptr);
    }

    setLookAndFeel(nullptr);
}

// Shared handler for standard OS shortcuts (undo, redo, save, open).
// These always work regardless of getAcceptsKeys() — they are fundamental
// editor operations, not "special keys" like j/k for file switching.

bool CommonPluginEditor::handleShortcut(const juce::KeyPress& key) {
    const auto letter = osci::shortcutKey(key);
    if (key.getModifiers().isCommandDown() && key.getModifiers().isShiftDown() && letter == 'Z') {
        undoRedoControls.redo();
        return true;
    } else if (key.getModifiers().isCommandDown() && letter == 'Z') {
        undoRedoControls.undo();
        return true;
    } else if (key.getModifiers().isCommandDown() && key.getModifiers().isShiftDown() && letter == 'S') {
        saveProjectAs();
        return true;
    } else if (key.getModifiers().isCommandDown() && letter == 'S') {
        saveProject();
        return true;
    } else if (key.getModifiers().isCommandDown() && letter == 'O') {
        openProject();
        return true;
    } else if (key.getModifiers().isCommandDown() && letter == 'N' && juce::JUCEApplicationBase::isStandaloneApp()) {
        resetToDefault();
        return true;
    } else if (key.getModifiers().isCommandDown() && key.getModifiers().isShiftDown() && letter == 'M') {
        audioProcessor.muteParameter->setBoolValueNotifyingHost(!audioProcessor.muteParameter->getBoolValue());
        return true;
    } else if (key.isKeyCode(juce::KeyPress::F11Key) && juce::JUCEApplicationBase::isStandaloneApp()) {
        toggleFullScreen();
        return true;
    } else if (key.isKeyCode(juce::KeyPress::escapeKey) && isFullScreen()) {
        toggleFullScreen();
        return true;
    }
    return false;
}

bool CommonPluginEditor::keyPressed(const juce::KeyPress& key) {
    // Standard OS shortcuts always work (not gated by getAcceptsKeys)
    if (handleShortcut(key))
        return true;

    // Other special keys gated by user preference
    if (!audioProcessor.getAcceptsKeys()) return false;

    return false;
}

// KeyListener callback — fires on the top-level component when no child has focus
bool CommonPluginEditor::keyPressed(const juce::KeyPress& key, juce::Component*) {
    return handleShortcut(key);
}

void CommonPluginEditor::openProject(const juce::File& file) {
    if (file != juce::File()) {
        auto data = juce::MemoryBlock();
        if (!file.loadFileAsData(data)) {
            osci::showOverlayMessage(*this, "Open Project Failed", "Could not read:\n" + file.getFullPathName());
            return;
        }
        // Saving would otherwise write the open project over a file that never loaded.
        if (CommonAudioProcessor::readProject(data.getData(), (int)data.getSize()) == nullptr) {
            osci::showOverlayMessage(*this, "Open Project Failed", appName + " can't read this project, so it may be damaged:\n" + file.getFullPathName());
            return;
        }
        audioProcessor.setStateInformation(data.getData(), data.getSize());
        audioProcessor.projectEdited = false;
        audioProcessor.currentProjectFile = file.getFullPathName();
        audioProcessor.setLastOpenedDirectory(file.getParentDirectory());
        audioProcessor.addRecentProjectFile(file);
        updateTitle();
    }
}

void CommonPluginEditor::openProject() {
    chooser = osci::makeFileChooser("Load " + appName + " Project", audioProcessor.getLastOpenedDirectory(), "*." + projectFileType, this);
    auto flags = juce::FileBrowserComponent::openMode |
        juce::FileBrowserComponent::canSelectFiles;

    juce::Component::SafePointer<CommonPluginEditor> safeThis(this);
    chooser->launchAsync(flags, [safeThis](const juce::FileChooser& chooser) {
        if (safeThis != nullptr)
            safeThis->openProject(chooser.getResult());
    });
}

void CommonPluginEditor::saveProject() {
    if (audioProcessor.currentProjectFile.isEmpty()) {
        saveProjectAs();
    } else {
        juce::Component::SafePointer<CommonPluginEditor> safeThis(this);
        const auto file = juce::File(audioProcessor.currentProjectFile);
        beforeSaving([safeThis, file] {
            if (safeThis == nullptr) {
                return;
            }
            auto data = juce::MemoryBlock();
            safeThis->audioProcessor.getStateInformation(data);
            if (!file.replaceWithData(data.getData(), data.getSize())) {
                osci::showOverlayMessage(*safeThis, "Save Project Failed", "Could not write:\n" + file.getFullPathName());
                return;
            }
            safeThis->audioProcessor.projectEdited = false;
            safeThis->projectSaved();
            safeThis->updateTitle();
        });
    }
}

void CommonPluginEditor::saveProjectAs() {
    // The current file, or a new one named for the project, so the dialog
    // offers a name rather than an empty field.
    auto start = audioProcessor.getLastOpenedDirectory();
    if (audioProcessor.currentProjectFile.isNotEmpty()) {
        start = juce::File(audioProcessor.currentProjectFile);
    } else {
        const auto named = juce::File::createLegalFileName(suggestedProjectName().trim());
        if (named.isNotEmpty()) {
            start = start.getChildFile(named + "." + projectFileType);
        }
    }
    chooser = osci::makeFileChooser("Save " + appName + " Project", start, "*." + projectFileType, this);
    auto flags = juce::FileBrowserComponent::saveMode;

    juce::Component::SafePointer<CommonPluginEditor> safeThis(this);
    chooser->launchAsync(flags, [safeThis](const juce::FileChooser& chooser) {
        if (safeThis == nullptr)
            return;

        auto file = chooser.getResult();
        if (file != juce::File()) {
            if (!file.hasFileExtension(safeThis->projectFileType)) {
                file = file.withFileExtension(safeThis->projectFileType);
            }
            safeThis->audioProcessor.setLastOpenedDirectory(file.getParentDirectory());
            safeThis->audioProcessor.currentProjectFile = file.getFullPathName();
            safeThis->audioProcessor.addRecentProjectFile(file);
            safeThis->saveProject();
        }
    });
}

void CommonPluginEditor::resetWindowSizeAndPosition() {
    auto* standaloneWindow = findParentComponentOfClass<juce::StandaloneFilterWindow>();
    if (standaloneWindow != nullptr) {
        standaloneWindow->setFullScreen(false);
        standaloneWindow->getProperties().remove(fullScreenProperty);
    }
    setSize(defaultEditorWidth, defaultEditorHeight);
    auto* window = getTopLevelComponent();
    if (window != nullptr && window != this) {
        window->centreWithSize(window->getWidth(), window->getHeight());
    }
}

void CommonPluginEditor::updateTitle() {
    // The project's file name, as each platform titles a document: on macOS
    // the name alone, beside the file's icon, with the dot in the close
    // button and "Edited" after it while unsaved; elsewhere "name - app",
    // with a star before it while unsaved. No project: the app's name.
    const juce::File project = audioProcessor.currentProjectFile.isEmpty() ? juce::File() : juce::File(audioProcessor.currentProjectFile);
    const auto edited = juce::JUCEApplicationBase::isStandaloneApp() && hasUnsavedChanges();
    juce::String title = appName;
#if JUCE_MAC
    if (project != juce::File()) {
        title = project.getFileName();
    }
    if (edited) {
        title += juce::String(juce::CharPointer_UTF8(" \xe2\x80\x94 Edited"));
    }
#else
    if (project != juce::File()) {
        title = project.getFileName() + " - " + appName;
    }
    if (edited) {
        title = "*" + title;
    }
#endif
    auto* window = getTopLevelComponent();
    window->setName(title);
    auto* peer = window->getPeer();
    if (peer != nullptr) {
        peer->setDocumentEditedStatus(edited);
        peer->setRepresentedFile(project);
    }
}

void CommonPluginEditor::openAudioSettings() {
    osci::showStandaloneAudioSettingsOverlay(*this);
}

void CommonPluginEditor::openLicenseAndUpdates() {
    const auto legalConfig = osci::makeProductUpdateConfig();
    const auto documents = osci::LegalState::documentsFor(legalConfig.productSlug, legalConfig.currentVersion);
    osci::LegalState legalState;
    if (!legalState.hasAcknowledged(documents)) {
        const juce::Component::SafePointer<CommonPluginEditor> owner(this);
        osci::LegalOverlay::ensure(*this, documents, [owner] {
            if (owner != nullptr) { owner->openLicenseAndUpdates(); }
        }, legalConfig.productSlug, legalConfig.currentVersion);
        return;
    }
    if (findActiveOverlay<osci::LicenseAndUpdatesComponent>() != nullptr)
        return;

    showOverlay(std::make_unique<osci::LicenseAndUpdatesComponent>(
        audioProcessor.licenseManager,
        osci::makeProductUpdateConfig ([this] {
            refreshBetaUpdatesButton();
            resized();
        })));
}

void CommonPluginEditor::openPrivacyAndTerms() {
    const auto config = osci::makeProductUpdateConfig();
    showOverlay(std::make_unique<osci::LegalOverlay>(
        osci::LegalState::documentsFor(config.productSlug, config.currentVersion),
        [] {}, true, config.productSlug, config.currentVersion));
}

void CommonPluginEditor::openRecordingSettings() {
    if (findActiveOverlay<RecordingSettingsOverlay>() != nullptr) {
        return;
    }

    const juce::Point<int> preferredContentSize { 430, 430 };
    recordingSettings.setSize(preferredContentSize.x, preferredContentSize.y);
    showOverlay(std::make_unique<RecordingSettingsOverlay>(recordingSettings, preferredContentSize));
}

void CommonPluginEditor::showPremiumSplashScreen() {
    openLicenseAndUpdates();
}

void CommonPluginEditor::renderAudioFileToVideo() {
#if !OSCI_PREMIUM
    showPremiumSplashScreen();
    return;
#else
    if (auto* existing = findActiveOverlay<OfflineRenderOverlay>()) {
        offlineRenderLog.event("existing render brought to front");
        existing->toFront(true);
        return;
    }

    offlineRenderLog.started();

    // Step 1: choose input audio file
    chooser = osci::makeFileChooser("Choose an input audio file", audioProcessor.getLastOpenedDirectory(), osci::files::audioWildcard(), this);

    auto openFlags = juce::FileBrowserComponent::openMode |
        juce::FileBrowserComponent::canSelectFiles;

    juce::Component::SafePointer<CommonPluginEditor> safeThis(this);
    offlineRenderLog.event("input selection requested");
    chooser->launchAsync(openFlags, [safeThis](const juce::FileChooser& inputChooser) {
        if (safeThis == nullptr) {
            offlineRenderLog.cancelled("input selection because editor closed");
            return;
        }

        const auto inputFile = inputChooser.getResult();
        if (inputFile == juce::File()) {
            offlineRenderLog.cancelled("input selection");
            return;
        }

        offlineRenderLog.event("input selected", "file=" + inputFile.getFileName());

        safeThis->audioProcessor.setLastOpenedDirectory(inputFile.getParentDirectory());

        // Defer the next native dialog until the input callback has returned, avoiding
        // overlapping its launch with JUCE's modal-dialog teardown on Windows.
        juce::MessageManager::callAsync([safeThis, inputFile] {
            if (safeThis == nullptr) {
                offlineRenderLog.cancelled("output selection because editor closed");
                return;
            }

            // Step 2: choose output video file (default: inputName + codec extension)
            const auto encodingConfiguration = safeThis->recordingSettings.createVideoEncodingConfiguration();
            const auto& ext = encodingConfiguration.fileExtension;
            const auto suggestedOutput = inputFile.getParentDirectory().getChildFile(inputFile.getFileNameWithoutExtension() + "." + ext);

            safeThis->chooser = osci::makeFileChooser("Choose an output video file", suggestedOutput, "*." + ext, safeThis.getComponent());

            auto saveFlags = juce::FileBrowserComponent::saveMode |
                juce::FileBrowserComponent::canSelectFiles |
                juce::FileBrowserComponent::warnAboutOverwriting;

            offlineRenderLog.event("output selection requested", "file=" + suggestedOutput.getFileName()
                + " parentExists=" + juce::String(suggestedOutput.getParentDirectory().isDirectory() ? "yes" : "no"));
            const auto selectionStarted = juce::Time::getMillisecondCounterHiRes();
            safeThis->chooser->launchAsync(saveFlags, [safeThis, inputFile, ext, encodingConfiguration, selectionStarted](const juce::FileChooser& outputChooser) {
                offlineRenderLog.event("output selection returned", "elapsedMs=" + juce::String(juce::Time::getMillisecondCounterHiRes() - selectionStarted, 0));
                if (safeThis == nullptr) {
                    offlineRenderLog.cancelled("output selection because editor closed");
                    return;
                }

                auto outputFile = outputChooser.getResult();
                if (outputFile == juce::File()) {
                    offlineRenderLog.cancelled("output selection");
                    return;
                }

                if (encodingConfiguration.preserveAlpha) {
                    outputFile = outputFile.withFileExtension("mov");
                } else if (outputFile.getFileExtension().isEmpty()) {
                    outputFile = outputFile.withFileExtension(ext);
                }

                offlineRenderLog.event("output selected", "file=" + outputFile.getFileName());
                safeThis->audioProcessor.setLastOpenedDirectory(outputFile.getParentDirectory());

                safeThis->startOfflineVideoRender(inputFile, inputFile, outputFile, encodingConfiguration, safeThis->visualiser.getRenderMode());
            });
        });
    });
#endif
}


#if OSCI_PREMIUM
void CommonPluginEditor::showOfflineRenderFailure(const juce::String& errorMessage, const juce::File&) {
    osci::showOverlayMessage(*this, "Render Failed", errorMessage.isNotEmpty() ? errorMessage : "An error occurred while rendering.");
}

bool CommonPluginEditor::startOfflineVideoRender(const juce::File& inputSignal, const juce::File& muxAudio, const juce::File& outputFile, VideoEncodingConfiguration encodingConfiguration, VisualiserRenderer::RenderMode initialRenderMode, std::function<void(bool succeeded)> completion, std::shared_ptr<VisualiserParameters> beam) {
    // The renderer owns its onFinished closure until after its destructor has
    // joined the worker and detached GL. This guard therefore safely retains
    // temporary signal/soundtrack files through success, cancellation or close.
    auto succeeded = std::make_shared<bool>(false);
    auto completionGuard = std::shared_ptr<void>(nullptr, [completion = std::move(completion), succeeded](void*) noexcept {
        if (completion) {
            try {
                completion(*succeeded);
            } catch (...) {
                // Resource cleanup must not throw out of component destruction.
            }
        }
    });
    auto* existing = findActiveOverlay<OfflineRenderOverlay>();
    if (existing != nullptr) {
        existing->toFront(true);
        return false;
    }
    const auto safeThis = juce::Component::SafePointer<CommonPluginEditor>(this);
    // Ensure FFmpeg exists. If it doesn't, this prompts the user to download it,
    // and the render starts once the download finishes instead of being dropped.
    // A working FFmpeg calls onSuccess straight away too, so retry only once deferred.
    auto deferred = std::make_shared<bool>(false);
    auto retry = [safeThis, deferred, inputSignal, muxAudio, outputFile, encodingConfiguration, initialRenderMode, completionGuard, succeeded, beam] {
        if (!*deferred || safeThis == nullptr) {
            return;
        }
        offlineRenderLog.event("FFmpeg downloaded", "retrying render");
        safeThis->startOfflineVideoRender(inputSignal, muxAudio, outputFile, encodingConfiguration, initialRenderMode, [completionGuard, succeeded](bool ok) {
            *succeeded = ok;
        }, beam);
    };
    // Rendered again if the FFmpeg this computer had lets it down, once there
    // is another; what's rendered is kept until then.
    const std::function<void()> again = [deferred, retry] {
        *deferred = true;
        retry();
    };
    if (!audioProcessor.ensureFFmpegExists(nullptr, retry)) {
        *deferred = true;
        offlineRenderLog.event("render deferred", "FFmpeg unavailable");
        return false;
    }

    offlineRenderLog.event("FFmpeg ready");

    // Stop any live recording and pause the main visualiser.
    if (audioProcessor.haltRecording != nullptr) {
        audioProcessor.haltRecording();
    }

    const bool wasVisualiserPaused = visualiser.isPaused();
    const bool wasOfflineRenderActive = audioProcessor.isOfflineRenderActive();

    // Make the plugin output silent and skip heavy processing during offline render.
    offlineRenderPreviousActiveState = wasOfflineRenderActive;
    audioProcessor.setOfflineRenderActive(true);

    auto resultHolder = std::make_shared<std::optional<OfflineAudioToVideoRendererComponent::Result>>();
    auto overlayHolder = std::make_shared<juce::Component::SafePointer<OfflineRenderOverlay>>();

    auto content = std::make_unique<OfflineAudioToVideoRendererComponent>(audioProcessor, audioProcessor.visualiserParameters, audioProcessor.threadManager, inputSignal, muxAudio,
        outputFile, initialRenderMode, encodingConfiguration, std::move(beam));

    content->setSize(700, 520);

    content->setOnFinished([safeThis, resultHolder, overlayHolder, outputFile, completionGuard, succeeded](OfflineAudioToVideoRendererComponent::Result r) {
        *succeeded = r.success;
        if (safeThis == nullptr) {
            offlineRenderLog.cancelled("result delivery because editor closed");
            return;
        }

        *resultHolder = r;

        if (r.success) {
            offlineRenderLog.completed();
            safeThis->audioProcessor.recordingExportCompleted(outputFile);
        } else if (r.cancelled) {
            offlineRenderLog.cancelled("render");
        } else {
            offlineRenderLog.failed("render", r.errorMessage);
        }

        auto* overlay = overlayHolder->getComponent();
        if (overlay != nullptr) {
            overlay->requestDismiss();
        }
    });

    auto* contentPtr = content.get();
    const juce::Point<int> preferredContentSize { content->getWidth(), content->getHeight() };
    auto overlay = std::make_unique<OfflineRenderOverlay>(std::move(content), preferredContentSize, offlineRenderTitle());
    *overlayHolder = overlay.get();

    overlay->onDismissRequested = [safeThis, wasVisualiserPaused, wasOfflineRenderActive, resultHolder, outputFile, again] {
        if (safeThis == nullptr) {
            return;
        }

        safeThis->audioProcessor.setOfflineRenderActive(wasOfflineRenderActive);
        safeThis->offlineRenderPreviousActiveState.reset();
        safeThis->visualiser.restoreAfterOfflineRender(safeThis->audioProcessor.getEffectiveSampleRate());
        safeThis->visualiser.setPaused(wasVisualiserPaused, false);

        if (resultHolder != nullptr && resultHolder->has_value()) {
            const auto& r = resultHolder->value();
            if (!r.success && !r.cancelled && r.byFFmpeg && safeThis->audioProcessor.refuseInstalledFFmpeg() && safeThis->canOfferDownloads()) {
                offlineRenderLog.event("installed FFmpeg failed", "asking for a download");
                // Once this one has gone.
                juce::MessageManager::callAsync([safeThis, again] {
                    if (safeThis != nullptr) { safeThis->audioProcessor.ensureFFmpegExists(nullptr, again, "The FFmpeg on your computer couldn't make this video. Would you like to download one that's known to work, and carry on?"); }
                });
            } else if (!r.success && !r.cancelled) {
                safeThis->showOfflineRenderFailure(r.errorMessage, outputFile);
            }
        }
    };

    showOverlay(std::move(overlay));
    offlineRenderLog.event("render UI opened");
    contentPtr->start();
    return true;
}
#endif

void CommonPluginEditor::resetToDefault() {
    juce::StandaloneFilterWindow* window = findParentComponentOfClass<juce::StandaloneFilterWindow>();
    if (window != nullptr) {
        // This deletes this editor and its processor, so nothing of theirs may
        // be touched after it. The new ones start unedited and title the window.
        window->resetToDefaultState();
    }
}

void CommonPluginEditor::toggleFullScreen() {
#if JUCE_WINDOWS
    juce::StandaloneFilterWindow* window = findParentComponentOfClass<juce::StandaloneFilterWindow>();
    if (window != nullptr) {
        const bool fullScreen = !isFullScreen();
        window->getProperties().set(fullScreenProperty, fullScreen);

        if (fullScreen) {
            // Store the current window bounds before going fullscreen
            window->getProperties().set(windowedBoundsProperty, window->getBounds().toString());

            // Get the display that contains the window
            auto& displays = juce::Desktop::getInstance().getDisplays();
            auto* display = displays.getDisplayForRect(window->getBounds());

            if (display != nullptr) {
                // Set window to cover the entire screen
                window->setFullScreen(true);
                window->setBounds(display->totalArea);
            }
        } else {
            // Restore the previous windowed bounds
            window->setFullScreen(false);
            const auto windowedBounds = juce::Rectangle<int>::fromString(window->getProperties()[windowedBoundsProperty].toString());
            if (!windowedBounds.isEmpty()) {
                window->setBounds(windowedBounds);
            }
        }
    }
#else
    juce::StandaloneFilterWindow* window = findParentComponentOfClass<juce::StandaloneFilterWindow>();
    if (window != nullptr) {
        window->setFullScreen(!window->isFullScreen());
    }
#endif
}

bool CommonPluginEditor::isFullScreen() {
#if JUCE_WINDOWS
    // Windows counts a maximised window as full screen: only ours is.
    auto* window = findParentComponentOfClass<juce::StandaloneFilterWindow>();
    return window != nullptr && static_cast<bool>(window->getProperties()[fullScreenProperty]);
#else
    auto* window = findParentComponentOfClass<juce::StandaloneFilterWindow>();
    return window != nullptr && window->isFullScreen();
#endif
}
