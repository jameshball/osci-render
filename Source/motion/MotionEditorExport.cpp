#include "MotionEditor.h"
#include "import/VideoSourcePreparer.h"
#include "../JucewrightAutomation.h"
#include "render/OfflineVisualiserParameters.h"
#include "export/SignalExporter.h"
#include "export/SoundtrackExporter.h"
#include "ui/VideoExportSettings.h"
#include <iostream>

namespace {
struct MotionVideoTemporaryFiles {
    const juce::File directory = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("osci-motion-video-" + juce::Uuid().toString());
    ~MotionVideoTemporaryFiles() { directory.deleteRecursively(); }
    juce::File signal() const { return directory.getChildFile("beam.wav"); }
    juce::File soundtrack() const { return directory.getChildFile("soundtrack.wav"); }
};
}

juce::String MotionEditor::exportName() const {
    return processor.currentProjectFile.isNotEmpty() ? juce::File(processor.currentProjectFile).getFileNameWithoutExtension() : juce::String(processor.document.mainProject().name);
}

juce::File MotionEditor::defaultExportFile(const juce::String& extension) const {
    const auto stem = juce::File::createLegalFileName(exportName().trim());
    return processor.getLastOpenedDirectory().getChildFile((stem.isEmpty() ? juce::String("composition") : stem) + "." + extension);
}

juce::File MotionEditor::withExtension(juce::File chosen, const juce::String& extension) {
    return chosen.getFileExtension().isEmpty() ? chosen.withFileExtension(extension) : chosen;
}

void MotionEditor::whenReplaceable(const juce::File& chosen, const juce::File& destination, std::shared_ptr<ExportState> state, std::function<void()> then) {
    if (destination == chosen || !destination.existsAsFile()) {
        then();
        return;
    }
    // Not exporting while it asks: Cancel leaves nothing started.
    exportState.reset();
    const juce::Component::SafePointer<MotionEditor> owner(this);
    motion::ui::MessageSheet::show(*this, "Replace " + destination.getFileName() + "?", "A file of that name is already there.", "Replace", [owner, state, then] {
        if (owner == nullptr) {
            return;
        }
        owner->exportState = state;
        then();
    }, {}, true);
}

void MotionEditor::exported(const juce::File& file) {
#if JUCE_MAC
    const juce::String reveal = "Show in Finder";
#else
    const juce::String reveal = "Show in folder";
#endif
    // It stays: a long export may finish with no one watching.
    statusBar.show("Exported " + file.getFileName(), reveal, [file] { file.revealToUser(); }, true);
}

// The range an export can cover: the main composition, and its loop if set.
// Its loop is offered only while the main composition is open: the loop on
// the ruler in a nested one is that one's, not what exports.
static MotionExportRange::Options exportRangeOf(const motion::Project& project, bool nested) {
    const auto loop = project.hasLoop() && !nested ? std::optional<MotionExportRange::Span>(MotionExportRange::Span {project.loopStart, project.loopEnd}) : std::nullopt;
    return {project.timeGrid(), project.duration, loop, project.looping};
}

// What the export draws: the whole composition (nothing to cut), or a span of it.
static std::optional<motion::Stretches> stretchesOf(MotionExportRange::Span span, double duration) {
    if (span.start <= 0 && span.end >= duration) { return std::nullopt; }
    return motion::Stretches {{{span.start, span.end}}};
}

// How a video's audio is encoded. The beam's XY is the first two channels of
// the signal the picture is drawn from (XYRGB), taken from it as they are.
static juce::StringArray videoAudioArgs(bool pcm, bool beam) {
    juce::StringArray args;
    if (beam) { args.addArray({"-af", "pan=stereo|c0=c0|c1=c1"}); }
    args.addArray(pcm ? juce::StringArray {"-c:a", "pcm_s16le"} : juce::StringArray {"-c:a", "aac", "-b:a", "384k"});
    return args;
}

bool MotionEditor::waitsForCapture(bool video, std::function<void()> exportWithout) {
    const auto live = processor.document.liveSourcesInUse();
    if (live.empty()) { return false; }
    juce::StringArray names;
    for (const auto& source : live) { names.add(source->name); }
    const auto many = live.size() > 1;
    // Blender's sources play in Blender; a shared picture plays in its app.
    const auto blender = std::all_of(live.begin(), live.end(), [](const auto& source) { return source->extension.equalsIgnoreCase(".blender"); });
    const auto sounds = std::all_of(live.begin(), live.end(), [](const auto& source) { return motion::livesound::isSource(source->extension); });
    const auto message = sounds ? "Export can't hear live sound. Record " + (many ? "them while they play" : names[0] + " while it plays") + ": what follows it then follows the recording, and you can export."
        : blender
        ? "Export draws every frame offline, so it can't wait for Blender to send them. Record " + (many ? "each of them" : names[0]) + " while it plays in Blender: its clips then draw the recording, and you can export."
        : "Export draws every frame offline, so it can't wait for live sources. Record " + (many ? "them while they play: their clips then draw the recordings, and you can export." : names[0] + " while it plays: its clips then draw the recording, and you can export.");
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const auto first = live.front()->id;
    auto sheet = std::make_unique<motion::ui::MessageSheet>("Record before exporting", message, "Go to Record", [owner, live, first, video] {
        if (owner == nullptr) { return; }
        owner->captureForExport = first;
        owner->captureForExportGeneration = owner->processor.document.generation();
        owner->captureForVideo = video;
        // Off, there would be nothing to record yet.
        for (const auto& source : live) {
            const auto sound = owner->processor.soundInputs().sound(source->id);
            const auto webcam = owner->processor.textureInputs().webcam(source->id);
            if (sound.has_value() && !sound->on) { owner->processor.soundInputs().turn(source->id, true); }
            if (webcam.has_value() && !webcam->on) { owner->processor.textureInputs().turn(source->id, true); }
        }
        owner->showLiveSettings(first);
    }, names.joinIntoString(", "));
    sheet->addAlternative(many ? "Export without them" : "Export without it", std::move(exportWithout));
    motion::ui::Sheet::show(*this, std::move(sheet));
    return true;
}

VideoEncodingConfiguration MotionEditor::exportConfiguration(const motion::Project& project) {
    auto config = recordingSettings.createVideoEncodingConfiguration();
    const auto& settings = project.exportSettings;
    config.renderSize = {settings.width, settings.height};
    config.preserveAlpha = settings.transparent;
    config.codec = config.preserveAlpha ? VideoCodec::ProRes4444 : static_cast<VideoCodec>(settings.codec);
    config.crf = settings.crf;
    config.includeAudio = settings.soundtrack;
    config.frameRate = project.frameRate;
    const auto& info = VideoEncodingConstants::getVideoCodecInfo(config.codec);
    config.fileExtension = config.preserveAlpha ? "mov" : info.defaultFileExtension;
    return config;
}

juce::String MotionEditor::videoFailure(const juce::String& extension, const juce::String& message) {
#if OSCI_PREMIUM
    if (osci::files::isVideo(extension) && processor.refuseInstalledFFmpeg()) { return message + " Try again and a different FFmpeg will be used."; }
#endif
    return message;
}

bool MotionEditor::ffmpegReady(std::function<void()> resume) {
#if OSCI_PREMIUM
    messages.settle("ffmpeg");
    // In place already: checked, and nothing to resume (its success
    // callback would run at once and call back in here).
    if (processor.hasFFmpeg()) {
        motion::VideoSourcePreparer::usualDecoder() = processor.getFFmpegFile();
        return true;
    }
    if (ffmpegDownloader.isThreadRunning()) {
        statusBar.showWorking("Downloading FFmpeg...");
        return false;
    }
    const juce::Component::SafePointer<MotionEditor> self(this);
    ffmpegDownloader.onProgress = [self](double fraction) {
        if (self == nullptr) { return; }
        self->statusBar.showWorking(fraction < 0 ? juce::String("Downloading FFmpeg...") : "Downloading FFmpeg... " + juce::String(juce::roundToInt(fraction * 100)) + "%");
    };
    ffmpegDownloader.onFailedDownload = [self, resume] {
        if (self == nullptr) { return; }
        self->statusBar.doneWorking();
        self->say(Message::failed("Couldn't download FFmpeg, which video needs. Check the internet connection.").about("ffmpeg").with("Try again", [self, resume] {
            if (self != nullptr && self->ffmpegReady(resume)) { resume(); }
        }));
    };
    return processor.ensureFFmpegExists([self] { if (self != nullptr) { self->statusBar.showWorking("Downloading FFmpeg..."); } },
                                        [self, resume] {
                                            if (self == nullptr) { return; }
                                            motion::VideoSourcePreparer::usualDecoder() = self->processor.getFFmpegFile();
                                            self->statusBar.show("FFmpeg is ready.");
                                            // Videos set aside for it go first, then any dropped while it came.
                                            auto& waiting = self->videosAwaitingFFmpeg;
                                            self->preparationRequests.insert(self->preparationRequests.begin(), waiting.begin(), waiting.end());
                                            waiting.clear();
                                            resume();
                                            self->showNextPreparationSettings();
                                        });
#else
    juce::ignoreUnused(resume);
    return false;
#endif
}

void MotionEditor::exportVideo(bool leaveOutLive) {
#if OSCI_PREMIUM
    const juce::Component::SafePointer<MotionEditor> self(this);
    if (exportState != nullptr || waitsForSliderBakes([self, leaveOutLive] { if (self != nullptr) { self->exportVideo(leaveOutLive); } })) { return; }
    if (!leaveOutLive && waitsForCapture(true, [self] { if (self != nullptr) { self->exportVideo(true); } })) { return; }
    if (!ffmpegReady([self, leaveOutLive] { if (self != nullptr) { self->exportVideo(leaveOutLive); } })) { return; }
    std::shared_ptr<OfflineVisualiserParameters> beamSnapshot;
    try {
        beamSnapshot = std::make_shared<OfflineVisualiserParameters>(processor.visualiserParameters, OfflineVisualiserParameters::ExternalModulation::replace);
    } catch (const std::exception& error) {
        say(Message::failed("Couldn't capture the beam settings: " + juce::String(error.what())).about("export"));
        return;
    }
    const auto project = leaveOutLive ? motion::Document::withoutLiveSources(processor.document.mainProject()) : processor.document.mainProject();
    auto config = exportConfiguration(project);
    const auto renderMode = visualiser.getRenderMode();
    auto state = std::make_shared<ExportState>();
    state->sampleRate = processor.exportSampleRate();
    exportState = state;
    const juce::Component::SafePointer<MotionEditor> owner(this);
    // The beam if this project's last video carried it, else its sound if it
    // has any: a project without sound exports silent unless the beam is chosen.
    const auto hasSound = soundtrackClip() != 0;
    const auto beamLastTime = videoBeamGeneration == processor.document.generation();
    const auto initialAudio = beamLastTime ? std::optional<MotionProcessor::OutputMode>(MotionProcessor::OutputMode::xy)
        : config.includeAudio && hasSound ? std::optional<MotionProcessor::OutputMode>(MotionProcessor::OutputMode::soundtrack) : std::nullopt;
    auto settings = std::make_unique<MotionVideoExportSettings>(config, static_cast<VideoCodec>(project.exportSettings.codec), initialAudio, hasSound, exportName(), exportRangeOf(project, processor.document.editingComposition() != 0));
    auto* settingsPointer = settings.get();
    settingsPointer->onCustomCanvas = [owner, settingsPointer](juce::Component& anchor, VisualiserRenderSize shown) {
        if (owner == nullptr) { return; }
        owner->pickCanvas(anchor, shown, [settingsPointer](VisualiserRenderSize size) { settingsPointer->setCanvas(size); });
    };
    auto accepted = std::make_shared<bool>(false);
    const juce::Component::SafePointer<osci::ComponentOverlay> settingsOverlay(motion::ui::Sheet::show(*this, std::move(settings), [owner, state, accepted] {
        if (!*accepted && owner != nullptr && owner->exportState == state) { owner->exportState.reset(); }
    }));
    settingsPointer->onExport = [owner, state, project, beamSnapshot, renderMode, settingsOverlay, accepted](VideoEncodingConfiguration config, std::optional<MotionProcessor::OutputMode> audio, MotionExportRange::Span span) {
        if (owner == nullptr || *accepted) { return; }
        *accepted = true;
        state->stretches = stretchesOf(span, project.duration);
        state->videoBeam = audio == MotionProcessor::OutputMode::xy;
        owner->videoBeamGeneration = state->videoBeam ? std::optional<std::uint64_t>(owner->processor.document.generation()) : std::nullopt;
        juce::MessageManager::callAsync([owner, state, project, beamSnapshot, renderMode, config, settingsOverlay] {
            // Dismiss only after the settings button callback has returned: the
            // overlay owns that callback and its captured project snapshot.
            if (settingsOverlay != nullptr) { settingsOverlay->requestDismiss(); }
            // What was chosen is the project's, for next time and to save,
            // the canvas too: one step, only once it exports.
            if (owner != nullptr) {
                auto chosen = owner->processor.document.mainProject().exportSettings;
                chosen.width = config.renderSize.width;
                chosen.height = config.renderSize.height;
                chosen.transparent = config.preserveAlpha;
                if (!config.preserveAlpha) { chosen.codec = static_cast<int>(config.codec); }
                chosen.crf = config.crf;
                // The beam is this session's choice: Sound or none stays the project's.
                if (!state->videoBeam) { chosen.soundtrack = config.includeAudio; }
                if (!(chosen == owner->processor.document.mainProject().exportSettings)) {
                    owner->processor.document.edit("Change export settings", [chosen](motion::Project& updated) { updated.exportSettings = chosen; });
                }
            }
            if (owner == nullptr) { return; }
            // Automation names the file itself: a native save panel can't be driven.
            const auto automated = osci::isJucewrightAutomationLaunch() ? juce::SystemStats::getEnvironmentVariable("OSCI_MOTION_EXPORT_FILE", {}) : juce::String();
            if (automated.isNotEmpty()) {
                owner->startVideoExport(state, project, beamSnapshot, renderMode, config, juce::File(automated), {});
                return;
            }
            owner->chooser = std::make_unique<juce::FileChooser>("Export composition video", owner->defaultExportFile(config.fileExtension), "*." + config.fileExtension);
            owner->chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                | juce::FileBrowserComponent::warnAboutOverwriting, [owner, state, project, beamSnapshot, renderMode, config](const juce::FileChooser& selected) {
                if (owner == nullptr) { return; }
                if (selected.getResult() == juce::File()) { owner->exportState.reset(); return; }
                const auto destination = withExtension(selected.getResult(), config.fileExtension);
                if (!destination.getFileExtension().equalsIgnoreCase("." + config.fileExtension)) {
                    owner->exportState.reset();
                    owner->say(Message::failed(juce::String(VideoEncodingConstants::getVideoCodecInfo(config.codec).displayName) + " videos are ." + config.fileExtension + " files. Export again and name it ." + config.fileExtension + ".").about("export"));
                    return;
                }
                owner->processor.setLastOpenedDirectory(destination.getParentDirectory());
                owner->whenReplaceable(selected.getResult(), destination, state, [owner, state, project, beamSnapshot, renderMode, config, destination] {
                    owner->startVideoExport(state, project, beamSnapshot, renderMode, config, destination, {});
                });
            });
        });
    };
#endif
}

void MotionEditor::startVideoExport(std::shared_ptr<ExportState> state, motion::Project project, std::shared_ptr<OfflineVisualiserParameters> beamSnapshot,
    VisualiserRenderer::RenderMode renderMode, VideoEncodingConfiguration config, juce::File destination, std::function<void(bool)> finished) {
#if OSCI_PREMIUM
    messages.settle("export");
    auto& recording = processor.recordingParameters;
    recording.setCanvasSize(config.renderSize);
    recording.frameRate.setUnnormalisedValueNotifyingHost(static_cast<float>(config.frameRate));
    recording.qualityParameter.setUnnormalisedValueNotifyingHost(RecordingParameters::qualityForCRF(config.crf));
    recording.losslessVideo.setBoolValue(config.crf == 0);
    recording.recordAudio.setBoolValue(config.includeAudio);
    config.audioCodecArgs = videoAudioArgs(VideoEncodingConstants::getVideoCodecInfo(config.codec).proRes || config.preserveAlpha, state->videoBeam);
    recording.videoCodec = config.codec;
    recording.compressionPreset = config.compressionPreset;
    if (beamSnapshot != nullptr) { beamSnapshot->params.transparentBackground->setBoolValue(config.preserveAlpha); }
    const juce::Component::SafePointer<MotionEditor> owner(this);
    juce::MessageManager::callAsync([owner, state, project, beamSnapshot, renderMode, config, destination, finished] {
        if (owner == nullptr) { return; }
        // The beam's audio comes from the signal already prepared.
        state->videoWithAudio = config.includeAudio && !state->videoBeam;
        auto content = std::make_unique<motion::ui::ProgressSheet>("Exporting video", destination.getFileName(), state->videoWithAudio ? "Preparing the beam signal and audio..." : "Preparing the beam signal...", [state] {
            // The sound takes a moment beside the beam.
            return state->videoWithAudio ? 0.9 * state->progress.value() + 0.1 * state->soundtrackProgress.load() : state->progress.value();
        }, [state] { state->cancelled.store(true); }, "Cancel video preparation", [state] {
            const auto& progress = state->progress;
            return progress.workingOutFrames() ? "Working out frames, " + juce::String(progress.framesDone()) + " of " + juce::String(progress.frames.load()) + "..." : juce::String();
        });
        const juce::Component::SafePointer<osci::ComponentOverlay> preparationOverlay(motion::ui::Sheet::show(*owner.getComponent(), std::move(content)));
        // The worker owns one immutable prepared snapshot for both WAVs.
        // What the editor has baked already isn't baked again.
        const auto baked = owner->processor.hiddenLineBake();
        owner->exports.addJob([owner, state, project, beamSnapshot, renderMode, config, destination, preparationOverlay, finished, baked] {
            std::shared_ptr<const motion::PreparedBeam> picture;
            std::shared_ptr<MotionVideoTemporaryFiles> temporary;
            auto result = juce::Result::ok();
            try {
                temporary = std::make_shared<MotionVideoTemporaryFiles>();
                result = temporary->directory.createDirectory();
                if (result.wasOk() && !state->cancelled.load()) {
                    const auto rate = state->sampleRate;
                    const motion::PreparedComposition prepared(project, rate, &state->cancelled, motion::CompositionPurpose::signal, motion::scopeReach(config.renderSize.width, config.renderSize.height));
                    picture = std::make_shared<const motion::PreparedBeam>(prepared.beam);
                    result = motion::SignalExporter::write(prepared, temporary->signal(), rate, state->cancelled, &state->progress, baked.get(), state->stretches.has_value() ? &*state->stretches : nullptr);
                    if (result.wasOk() && state->videoWithAudio) {
                        result = motion::SoundtrackExporter::write(prepared, temporary->soundtrack(), rate, state->cancelled, &state->soundtrackProgress, state->stretches.has_value() ? &*state->stretches : nullptr);
                    }
                }
            } catch (...) {
                result = juce::Result::fail("Couldn't prepare the video for export.");
            }
            // Native save-dialog callbacks have returned before this starts
            // the shared GL renderer and its own cancellable progress overlay.
            juce::MessageManager::callAsync([owner, state, temporary, result, beamSnapshot, picture, renderMode, config, destination, preparationOverlay, finished] {
                if (owner == nullptr) { return; }
                if (state->cancelled.load() || result.failed()) {
                    if (preparationOverlay != nullptr) { owner->dismissOverlay(preparationOverlay.getComponent()); }
                    owner->exportState.reset();
                    if (!state->cancelled.load()) {
                        owner->exportFailure = result.getErrorMessage();
                        owner->say(Message::failed(owner->exportFailure).about("export"));
                    }
                    if (finished) { finished(false); }
                    return;
                }
                auto startRender = [owner, state, temporary, config, destination, renderMode, beamSnapshot, picture, finished] {
                    if (owner == nullptr) { return; }
                    // Frames render in order from the start. Each has the Scope
                    // as it is when the frame starts, which is when what it
                    // shows is drawn as: read at its end, it would glow with
                    // the next one's hit.
                    if (picture != nullptr) {
                        auto slots = std::make_shared<motion::ScopeBeamSlots>(beamSnapshot->params);
                        beamSnapshot->params.applyExternalModulation = [picture, slots, state, rate = state->sampleRate, cursor = std::make_shared<juce::int64>(0)](int samples) {
                            const auto seconds = static_cast<double>(*cursor) / rate;
                            const auto now = picture->at(state->stretches.has_value() ? state->stretches->timeAt(seconds) : seconds);
                            for (std::size_t index = 0; index < now.size(); ++index) {
                                slots->fill(index, samples, [value = now[index]](int) { return value; });
                            }
                            *cursor += samples;
                        };
                    }
                    // A render that never starts still runs this completion (unsuccessful).
                    const auto audio = !config.includeAudio ? juce::File() : state->videoBeam ? temporary->signal() : temporary->soundtrack();
                    owner->startOfflineVideoRender(temporary->signal(), audio,
                        destination, config, renderMode, [owner, state, temporary, destination, finished](bool succeeded) {
                            // Completion can run from base-editor destruction;
                            // touch derived UI only in a later safe callback.
                            juce::MessageManager::callAsync([owner, state, destination, finished, succeeded] {
                                if (owner == nullptr) { return; }
                                if (owner->exportState == state) { owner->exportState.reset(); }
                                if (succeeded && !state->cancelled.load()) { owner->exported(destination); }
                                if (finished) { finished(succeeded); }
                            });
                        }, beamSnapshot != nullptr ? std::shared_ptr<VisualiserParameters>(beamSnapshot, &beamSnapshot->params) : nullptr);
                };
                if (preparationOverlay != nullptr) {
                    owner->dismissOverlay(preparationOverlay.getComponent(), std::move(startRender));
                } else {
                    startRender();
                }
            });
        });
    });
#else
    juce::ignoreUnused(state, project, beamSnapshot, renderMode, config, destination);
    if (finished) { finished(false); }
#endif
}

#if OSCI_PREMIUM
// A render that failed says so as osci-motion's other failures do.
void MotionEditor::showOfflineRenderFailure(const juce::String& errorMessage, const juce::File& outputFile) {
    exportFailure = errorMessage;
    motion::ui::MessageSheet::show(*this, "Couldn't export the video", errorMessage.isNotEmpty() ? errorMessage : "Something went wrong while rendering it.", "OK", {}, outputFile.getFileName());
}
#endif

// Standalone batch render: osci-motion --render-video <out.mp4> <project.osci-motion>
// opens the project, renders it with the canvas and project frame rate, then quits.
void MotionEditor::handleCommandLine(const juce::String& commandLine) {
    auto tokens = juce::StringArray::fromTokens(commandLine, " ", "\"");
    tokens.removeEmptyStrings();
    juce::StringArray remaining;
    for (int index = 0; index < tokens.size(); ++index) {
        const auto token = tokens[index].trim().unquoted();
        if (token == "--render-video" && index + 1 < tokens.size()) {
            commandLineRender = juce::File::createFileWithoutCheckingPath(tokens[++index].trim().unquoted());
            processor.keepLaunchSession();
            continue;
        }
        if (token.startsWith("--stills=")) {
            for (const auto& time : juce::StringArray::fromTokens(token.fromFirstOccurrenceOf("=", false, false), ",", {})) { commandLineStills.push_back(time.getDoubleValue()); }
            continue;
        }
        if (token.startsWith("-psn_")) { continue; }
        remaining.add(tokens[index]);
    }
    if (commandLineRender != juce::File()) {
        const auto project = remaining.isEmpty() ? juce::File() : juce::File::createFileWithoutCheckingPath(remaining[0].trim().unquoted());
        if (!project.existsAsFile() || !project.hasFileExtension(".osci-motion")) {
            failCommandLineRender("pass an existing .osci-motion project after --render-video <output>.");
            return;
        }
        // The render is of that project alone. What is open in a launch that
        // only renders is the last session, which is kept as it was, so its
        // unsaved changes are no matter; an app in use may not lose its own.
        if (!launched) {
            processor.document.markSaved();
        } else if (processor.document.unsaved()) {
            failCommandLineRender("the open project has unsaved changes; save it first.");
            return;
        }
        commandLineProject = CommandLineProject::waiting;
        commandLineProjectFile = project;
    }
    if (remaining.isEmpty()) { return; }
    const auto files = remaining.joinIntoString(" ");
    if (!launched) {
        // macOS asks for a launch's files again, on top of JUCE.
        if (files != launchFiles) { launchFiles = (launchFiles + " " + files).trim(); }
        return;
    }
    CommonPluginEditor::handleCommandLine(files);
}

void MotionEditor::failCommandLineRender(const juce::String& message) {
    std::cerr << "osci-motion render failed: " << message << std::endl;
    commandLineRender = juce::File();
    juce::JUCEApplicationBase::getInstance()->setApplicationReturnValue(1);
    juce::JUCEApplicationBase::quit();
}

void MotionEditor::continueCommandLineRender() {
#if OSCI_PREMIUM
    if (commandLineRender == juce::File() || commandLineRenderStarted || projectLoad != nullptr || processor.isPreparingComposition() || exportState != nullptr) { return; }
    if (commandLineProject == CommandLineProject::failed) { failCommandLineRender("the project couldn't be opened."); return; }
    if (commandLineProject != CommandLineProject::loaded) { return; }
    if (processor.getPreparationError().isNotEmpty()) { failCommandLineRender(processor.getPreparationError()); return; }
    // Lua sliders bake in the background: frames drawn before they land
    // would be drawn without them.
    sliderBakes.update();
    if (sliderBakes.busy()) { return; }
    const auto slidersFailed = sliderBakes.failure();
    if (slidersFailed.isNotEmpty()) { failCommandLineRender(slidersFailed); return; }
    commandLineRenderStarted = true;
    if (!processor.ensureFFmpegExists()) { failCommandLineRender("FFmpeg isn't installed. Open osci-motion and export a video once, and it will download it."); return; }
    std::shared_ptr<OfflineVisualiserParameters> beamSnapshot;
    try {
        beamSnapshot = std::make_shared<OfflineVisualiserParameters>(processor.visualiserParameters, OfflineVisualiserParameters::ExternalModulation::replace);
    } catch (const std::exception& error) {
        failCommandLineRender(error.what());
        return;
    }
    // Nothing waits for Blender here: live sources are left out, and said so.
    for (const auto& source : processor.document.liveSourcesInUse()) { std::cerr << "osci-motion: leaving out " << source->name << ", a live source. Record it in the app to render it." << std::endl; }
    const auto project = motion::Document::withoutLiveSources(processor.document.mainProject());
    auto config = exportConfiguration(project);
    if (!commandLineRender.hasFileExtension(config.fileExtension)) {
        failCommandLineRender("this project's video is " + juce::String(VideoEncodingConstants::getVideoCodecInfo(config.codec).displayName) + ", which goes in a ." + config.fileExtension + " file: name the output that.");
        return;
    }
    // As Export has it: no sound track for a project with no sound.
    config.includeAudio = config.includeAudio && commandLineStills.empty() && soundtrackClip() != 0;
    auto state = std::make_shared<ExportState>();
    state->sampleRate = processor.exportSampleRate();
    if (!commandLineStills.empty()) { state->stretches = motion::Stretches::upTo(commandLineStills, project.frameRate, project.duration); }
    exportState = state;
    const auto destination = commandLineRender;
    std::cout << "osci-motion rendering " << project.name << " at " << state->sampleRate << " Hz to " << destination.getFullPathName() << std::endl;
    const juce::Component::SafePointer<MotionEditor> owner(this);
    startVideoExport(state, project, beamSnapshot, visualiser.getRenderMode(), config, destination, [owner, destination](bool succeeded) {
        if (owner == nullptr) { return; }
        if (!succeeded) { owner->failCommandLineRender(owner->exportFailure.isNotEmpty() ? owner->exportFailure : juce::String("it stopped before it was finished.")); return; }
        std::cout << "osci-motion rendered " << destination.getFullPathName() << std::endl;
        juce::JUCEApplicationBase::quit();
    });
#endif
}

// An export drawn before the Lua sliders finish baking would leave them out,
// so it waits for them, and stops, saying why, if they can't be baked.
bool MotionEditor::waitsForSliderBakes(std::function<void()> resume) {
    sliderBakes.update();
    if (!sliderBakes.busy()) {
        const auto failed = sliderBakes.failure();
        if (failed.isNotEmpty()) { sayBakeFailed(failed); }
        return failed.isNotEmpty();
    }
    afterSliderBakes = std::move(resume);
    afterSliderBakesGeneration = processor.document.generation();
    statusBar.showWorking(waitingForSliderBakes);
    return true;
}

void MotionEditor::exportAudio() {
    if (exportState != nullptr) { return; }
    // Last time's choice, or the beam as the output plays it (sound chosen
    // last time but gone since falls back to it too).
    const auto routing = processor.getRouting();
    const auto beam = routing.beamOn() ? routing.beam : MotionProcessor::OutputMode::xy;
    const auto hasSound = soundtrackClip() != 0;
    auto initial = lastAudioExport.value_or(beam);
    if (initial == MotionProcessor::OutputMode::soundtrack && !hasSound) { initial = beam; }
    const auto& project = processor.document.mainProject();
    auto sheet = std::make_unique<MotionAudioExportSettings>(initial, hasSound, processor.exportSampleRate(), exportName(), exportRangeOf(project, processor.document.editingComposition() != 0));
    auto* raw = sheet.get();
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const juce::Component::SafePointer<osci::ComponentOverlay> overlay(motion::ui::Sheet::show(*this, std::move(sheet)));
    raw->onExport = [owner, overlay, duration = project.duration](MotionProcessor::OutputMode mode, MotionExportRange::Span span) {
        // Dismissed once the button's callback has returned: the overlay owns it.
        juce::MessageManager::callAsync([owner, overlay, mode, span, duration] {
            if (overlay != nullptr) { overlay->requestDismiss(); }
            if (owner == nullptr) { return; }
            owner->lastAudioExport = mode;
            owner->exportSignal(mode, false, stretchesOf(span, duration));
        });
    };
}

void MotionEditor::exportSignal(MotionProcessor::OutputMode mode, bool leaveOutLive, std::optional<motion::Stretches> stretches) {
    // The project's audio draws nothing: Lua sliders and live sources don't
    // matter to it.
    const auto beam = motion::beamOutputChannels(mode) > 0;
    const juce::Component::SafePointer<MotionEditor> self(this);
    if (exportState != nullptr || (beam && waitsForSliderBakes([self, mode, leaveOutLive, stretches] { if (self != nullptr) { self->exportSignal(mode, leaveOutLive, stretches); } }))) {
        return;
    }
    if (beam && !leaveOutLive && waitsForCapture(false, [self, mode, stretches] { if (self != nullptr) { self->exportSignal(mode, true, stretches); } })) {
        captureForSignal = mode;
        captureForSignalStretches = stretches;
        return;
    }
    auto state = std::make_shared<ExportState>();
    exportState = state;
    state->sampleRate = processor.exportSampleRate();
    state->stretches = stretches;
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const auto exportTo = [owner, state, leaveOutLive, mode, beam](const juce::File& chosen) {
        if (owner == nullptr) { return; }
        if (chosen == juce::File()) { owner->exportState.reset(); return; }
        const auto destination = withExtension(chosen, "wav");
        if (!destination.getFileExtension().equalsIgnoreCase(".wav")) {
            owner->exportState.reset();
            owner->say(Message::failed("Audio exports are .wav files. Export again and name it .wav.").about("export"));
            return;
        }
        owner->whenReplaceable(chosen, destination, state, [owner, state, leaveOutLive, mode, beam, destination] {
            const auto project = leaveOutLive ? motion::Document::withoutLiveSources(owner->processor.document.mainProject()) : owner->processor.document.mainProject();
            const auto reach = owner->processor.canvasReach();
            const auto baked = owner->processor.hiddenLineBake();
            // Its progress shows in the status bar, which the result then takes.
            owner->messages.settle("export");
            owner->exportTask = "Exporting " + destination.getFileName();
            owner->statusBar.showTask(owner->exportTask + motion::style::dot() + "0%", "Cancel", [state] { state->cancelled.store(true); });
            owner->exports.addJob([owner, state, project, destination, reach, baked, mode, beam] {
                const auto* stretches = state->stretches.has_value() ? &*state->stretches : nullptr;
                const auto result = beam ? motion::SignalExporter::write(project, destination, state->sampleRate, state->cancelled, &state->progress, reach, baked.get(), mode, stretches)
                                         : motion::SoundtrackExporter::write(project, destination, state->sampleRate, state->cancelled, &state->progress.written, stretches);
                juce::MessageManager::callAsync([owner, state, result, destination] {
                    if (owner == nullptr) {
                        return;
                    }
                    owner->exportState.reset();
                    owner->exportTask.clear();
                    owner->statusBar.endTask();
                    if (result.failed() && !state->cancelled.load()) {
                        owner->say(Message::failed(result.getErrorMessage()).about("export"));
                    } else if (result.wasOk() && !state->cancelled.load()) {
                        owner->exported(destination);
                    }
                });
            });
        });
    };
    // Automation names the file itself: a native save panel can't be driven.
    const auto automated = osci::isJucewrightAutomationLaunch() ? juce::SystemStats::getEnvironmentVariable("OSCI_MOTION_EXPORT_FILE", {}) : juce::String();
    if (automated.isNotEmpty()) {
        exportTo(juce::File(automated));
        return;
    }
    chooser = std::make_unique<juce::FileChooser>("Export " + motion::ui::output::exportName(mode) + motion::style::dot() + motion::style::kilohertz(state->sampleRate) + " float WAV",
        defaultExportFile("wav"), "*.wav");
    chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
        | juce::FileBrowserComponent::warnAboutOverwriting, [exportTo](const juce::FileChooser& selected) { exportTo(selected.getResult()); });
}
