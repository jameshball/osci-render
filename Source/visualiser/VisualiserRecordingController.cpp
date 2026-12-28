#include "VisualiserRecordingController.h"
#include "../JucewrightAutomation.h"

VisualiserRecordingController::VisualiserRecordingController(const juce::File& ffmpegExecutable)
#if OSCI_PREMIUM
    : encoderManager(std::make_unique<FFmpegEncoderManager>(ffmpegExecutable)),
      exporter(*encoderManager) {
#else
    {
    juce::ignoreUnused(ffmpegExecutable);
#endif
}

VisualiserRecordingController::~VisualiserRecordingController() {
    chooser.reset();
    // Export jobs use the encoder and exporter members until they finish.
    exportThreadPool.removeAllJobs(true, -1);
}

bool VisualiserRecordingController::wantsVideo(RecordingSettings& settings) const {
#if OSCI_PREMIUM
    return settings.recordingVideo();
#else
    juce::ignoreUnused(settings);
    return false;
#endif
}

LiveRecordingResult VisualiserRecordingController::start(RecordingSettings& settings, double sampleRate, const juce::File& ffmpeg) {
    if (finishing.load()) {
        return { false, "The last recording is still being saved. Try again in a moment." };
    }
#if OSCI_PREMIUM
    const bool captureVideo = settings.recordingVideo();
    const auto encodingConfiguration = settings.createVideoEncodingConfiguration();
    const bool captureAudio = encodingConfiguration.includeAudio;
    const bool preserveAlpha = captureVideo && encodingConfiguration.preserveAlpha;
    renderSize = encodingConfiguration.renderSize;
#else
    juce::ignoreUnused(settings, ffmpeg);
    const VideoEncodingConfiguration encodingConfiguration;
    const bool captureVideo = false;
    const bool captureAudio = true;
    const bool preserveAlpha = false;
    renderSize = {};
#endif

    if (!captureVideo && !captureAudio) {
        return { false, "Recording must capture video, audio, or both." };
    }

    const auto outputExtension = captureVideo ? encodingConfiguration.fileExtension : "wav";

    if (captureVideo) {
        if (encoderManager != nullptr) {
            encoderManager->setExecutable(ffmpeg);
            encoderManager->refreshAvailableEncoders();
        }
        if (encoderManager == nullptr || !encoderManager->supportsVideoCodec(encodingConfiguration.codec)) {
            return {
                false,
                preserveAlpha
                    ? "This FFmpeg installation does not include the ProRes 4444 encoder required for transparent video."
                    : "This FFmpeg installation does not include an encoder for the selected video codec.",
            };
        }
    }

    LiveRecordingConfiguration sessionConfiguration {
        .captureVideo = captureVideo,
        .captureAudio = captureAudio,
        .videoWidth = renderSize.width,
        .videoHeight = renderSize.height,
        .sampleRate = sampleRate,
        .videoFileExtension = outputExtension,
        .audioCodecArgs = encodingConfiguration.audioCodecArgs,
    };
    sessionConfiguration.buildVideoCommand = [this, encodingConfiguration, preserveAlpha](const juce::File& outputFile) {
        return encoderManager->buildVideoEncodingCommand(
            encodingConfiguration.codec,
            encodingConfiguration.crf,
            renderSize.width,
            renderSize.height,
            encodingConfiguration.frameRate,
            encodingConfiguration.compressionPreset,
            outputFile,
            preserveAlpha);
    };
    return session.start(sessionConfiguration);
}

LiveRecordingResult VisualiserRecordingController::stopAndChooseExport(const juce::File& destinationDirectory, const juce::String& fileNamePrefix, juce::Component* dialogParent, ExportCompletion completion) {
    if (!session.isRecording()) {
        return { false, "There is no active recording to stop." };
    }

    jassert(completion != nullptr);
    // Capture stops now, but FFmpeg can take minutes to finish the file at slow presets,
    // so it finishes on the export thread while the save dialog is open. The single
    // export thread runs the save job after it.
    session.stopCapture();
    const auto extension = session.getOutputFileExtension();
    const bool failedDuringTake = session.hasFailed();
    const auto failureDuringTake = session.getFailureMessage();
    auto take = std::make_shared<FinishedTake>();
    finishing.store(true);
    exportThreadPool.addJob([this, take] {
        auto* job = juce::ThreadPoolJob::getCurrentThreadPoolJob();
        take->artifacts = session.finish([job] { return job != nullptr && job->shouldExit(); });
        if (session.hasFailed()) {
            take->failure = session.getFailureMessage();
        }
        finishing.store(false);
    });
    if (failedDuringTake) {
        return { false, failureDuringTake };
    }

    const auto timestamp = juce::Time::getCurrentTime().formatted("%Y-%m-%d_%H-%M-%S");
    const auto suggestedFile = destinationDirectory.getChildFile(fileNamePrefix + "_" + timestamp + "." + extension);
    chooser = osci::makeFileChooser("Save recording", suggestedFile, "*." + extension, dialogParent);
    const auto flags = juce::FileBrowserComponent::saveMode
                     | juce::FileBrowserComponent::canSelectFiles
                     | juce::FileBrowserComponent::warnAboutOverwriting;
    chooser->launchAsync(flags, [this, take, extension, completion = std::move(completion)](const juce::FileChooser& fileChooser) {
        auto destination = fileChooser.getResult();
        if (destination == juce::File()) {
            return;
        }
        if (!destination.hasFileExtension(extension)) {
            destination = destination.withFileExtension(extension);
        }
        exportThreadPool.addJob([this, take, destination, completion = std::move(completion)] {
            auto result = take->failure.isNotEmpty() ? RecordingExportResult { false, take->failure, true }
                                                     : exporter.exportRecording(take->artifacts, destination);
            juce::MessageManager::callAsync([result = std::move(result), destination, completion = std::move(completion)]() mutable {
                if (completion != nullptr) {
                    completion(std::move(result), std::move(destination));
                }
            });
        });
    });
    return {};
}

void VisualiserRecordingController::discard() {
    // Interrupts a take still finishing in the background before the session is touched here.
    exportThreadPool.removeAllJobs(true, -1);
    session.finish([] { return true; });
}

LiveRecordingSession::VideoFrame VisualiserRecordingController::acquireVideoFrame(VisualiserRenderSize renderedSize) {
    if (renderedSize != renderSize) {
        return {};
    }
    return session.acquireVideoFrame();
}

void VisualiserRecordingController::writeAudioBlock(const juce::AudioBuffer<float>& buffer) {
    session.writeAudioBlock(buffer);
}
