#pragma once

#include <JuceHeader.h>

#include <osci_gui/visualiser/osci_VisualiserRenderer.h>
#include "RecordingSettings.h"

#if OSCI_PREMIUM

#include "../CommonPluginProcessor.h"
#include "../video/FFmpegEncoderManager.h"
#include <osci_file_import/osci_file_import.h>

class OfflineAudioToVideoRendererComponent;

class OfflineAudioToVideoRendererComponent : public juce::Component
{
public:
    struct Result
    {
        bool success = false;
        bool cancelled = false;
        // It was FFmpeg that failed, rather than the picture or the disk.
        bool byFFmpeg = false;
        juce::String errorMessage;
    };

    using FinishedCallback = std::function<void(Result)>;

    OfflineAudioToVideoRendererComponent(CommonAudioProcessor& processor,
                                        VisualiserParameters& visualiserParameters,
                                        osci::AudioBackgroundThreadManager& threadManager,
                                        const juce::File& inputAudioFile,
                                        const juce::File& muxAudioFile,
                                        const juce::File& outputVideoFile,
                                        VisualiserRenderer::RenderMode initialRenderMode,
                                        VideoEncodingConfiguration encodingConfiguration,
                                        std::shared_ptr<VisualiserParameters> beam = nullptr);

    ~OfflineAudioToVideoRendererComponent() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

    void start();
    void cancel();

    void setOnFinished(FinishedCallback cb) { onFinished = std::move(cb); }

private:
    class OfflinePreviewRenderer : public VisualiserRenderer
    {
    public:
        OfflinePreviewRenderer(VisualiserParameters& parameters,
                               osci::AudioBackgroundThreadManager& manager,
                               juce::WaitableEvent& glReadyEventToSignal);

        void newOpenGLContextCreated() override;
        void detach() { openGLContext.detach(); }

        void setPostRenderCallback(std::function<void()> cb) { postRenderCallback = std::move(cb); }
        void setPreRenderCallback(std::function<void()> cb) { preRenderCallback = std::move(cb); }

    private:
        juce::WaitableEvent& glReadyEvent;
    };

    class WorkerThread : public juce::Thread
    {
    public:
        WorkerThread(OfflineAudioToVideoRendererComponent& owner);
        void run() override;

    private:
        OfflineAudioToVideoRendererComponent& owner;
    };

    Result renderToFile();

    void setProgressAsync(double newProgress);
    void finishAsync(Result r);

    CommonAudioProcessor& processor;
    const VideoEncodingConfiguration encodingConfiguration;

    const juce::File inputAudioFile;
    const juce::File muxAudioFile;
    const juce::File outputVideoFile;

    // Must outlive preview, and keep alive whatever owns its parameters
    // (VisualiserParameters does not): alias the owner, as osci-motion does.
    const std::shared_ptr<VisualiserParameters> beam;
    juce::WaitableEvent glReadyEvent;
    OfflinePreviewRenderer preview;

    double progressValue = 0.0;
    juce::ProgressBar progressBar { progressValue };
    juce::TextButton cancelButton { "Cancel" };

    const VisualiserRenderer::RenderMode initialRenderMode;

    std::atomic<bool> cancelRequested { false };
    std::unique_ptr<WorkerThread> worker;

    juce::CriticalSection frameLock;
    std::vector<unsigned char> framePixels;
    std::atomic<int> capturedFrameCount { 0 };

    std::atomic<int> lastPostedProgressPercent { -1 };

    FinishedCallback onFinished;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OfflineAudioToVideoRendererComponent)
};

#endif // OSCI_PREMIUM
