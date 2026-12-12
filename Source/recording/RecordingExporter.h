#pragma once

#include "LiveRecordingSession.h"

class FFmpegEncoderManager;

struct RecordingExportResult {
    bool succeeded = true;
    juce::String message;
    // The take itself failed (FFmpeg couldn't finish it), not the save.
    bool recordingFailed = false;

    explicit operator bool() const { return succeeded; }
};

class RecordingExporter final {
public:
    RecordingExporter() = default;
    explicit RecordingExporter(FFmpegEncoderManager& encoderManager);

    RecordingExportResult exportRecording(const LiveRecordingArtifacts& artifacts,
                                            const juce::File& destination) const;

private:
    FFmpegEncoderManager* encoderManager = nullptr;
};
