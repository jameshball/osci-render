/*
  ==============================================================================

    This file contains the basic framework code for a JUCE plugin processor.

  ==============================================================================

*/

#pragma once

#include <JuceHeader.h>
#include <any>
#include <osci_file_import/osci_file_import.h>

#include "audio/platform/InternalSampleRateController.h"
#include "visualiser/VisualiserSettings.h"
#include "visualiser/RecordingSettings.h"

class AudioPlayerListener {
public:
    virtual void parserChanged() = 0;
};

class CommonAudioProcessor  : public juce::AudioProcessor, public juce::Timer,
                              public juce::ValueTree::Listener
                            #if JucePlugin_Enable_ARA
                             , public juce::AudioProcessorARAExtension
                            #endif
{
public:
    CommonAudioProcessor(const BusesProperties& busesProperties);
    ~CommonAudioProcessor() override;

    void addAllParameters();
    // Parameters left out of undo/redo; a product may leave out more (view
    // toggles that are not edits). Called by addAllParameters, which each
    // derived constructor calls, never the base constructor.
    virtual bool isUndoExcluded(const juce::String& paramID) const { return paramID == "visualiserFullScreen"; }

    juce::UndoManager& getUndoManager() { return undoManager; }
    juce::String getProductSlug() const;
    void clearRecentProjectFiles();
    void removeRecentProjectFile(const juce::File& file);
    void recordingExportCompleted(const juce::File& file);
    juce::File getRecentRecordingFile(int index) const;
    int createRecentRecordingsPopupMenuItems(juce::PopupMenu& menuToAddItemsTo, int baseItemId);

    void prepareToPlay (double sampleRate, int samplesPerBlock) override final;
    void releaseResources() override;

   #ifndef JucePlugin_PreferredChannelConfigurations
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
   #endif

    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override final;
    virtual void processBlockInternal(juce::AudioBuffer<float>&, juce::MidiBuffer&) = 0;
    // What processBlockInternal made, once brought to the device's rate.
    virtual void afterDeviceRate(juce::AudioBuffer<float>&) {}
    virtual void prepareToPlayInternal(double effectiveSampleRate, int internalSamplesPerBlock) {}
    virtual bool supportsInternalSampleRateOverride() const { return false; }

    juce::AudioProcessorEditor* createEditor() override = 0;

    bool hasEditor() const override;

    const juce::String getName() const override;

    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;
    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;
    double getSampleRate();
    double getEffectiveSampleRate();
    double getInternalSampleRateRatio() const { return internalSampleRate.getRatio(); }
    bool canSetInternalSampleRateRatio(double ratio) const;
    void setInternalSampleRateRatio(double ratio);
    // A processing rate chosen outright, in place of the ratio, resampled to
    // the device as it plays (osci-motion's project rate); never remembered
    // for the app.
    void setProcessingSampleRate(double rate);
    void loadAudioFile(const juce::File& file);
    virtual void loadAudioFile(std::unique_ptr<juce::InputStream> stream);
    virtual void stopAudioFile();
    virtual void serviceDeferredAudioSourceChanges() {}
    void addAudioPlayerListener(AudioPlayerListener* listener);
    void removeAudioPlayerListener(AudioPlayerListener* listener);
    std::any getProperty(const std::string& key);
    std::any getProperty(const std::string& key, std::any defaultValue);
    void setProperty(const std::string& key, std::any value);
    
#if OSCI_PREMIUM
    // The FFmpeg to use: the one the app downloaded, or one found already
    // installed (see InstalledFFmpeg.h). With neither, where a download goes.
    juce::File getFFmpegFile() const;
    // Whether there is one that works, looking for an installed one if the app
    // has none of its own (which can take a second the first time).
    bool hasFFmpeg();

    // Check if ffmpeg exists, if not download it
    bool ensureFFmpegExists(std::function<void()> onStart = nullptr, std::function<void()> onSuccess = nullptr, const juce::String& question = "FFmpeg is required to process video files.\n\nWould you like to download it now?");
    // An FFmpeg job failed. If it was an installed one, it isn't used again, so
    // the next try offers a download. True if it was.
    bool refuseInstalledFFmpeg();
    // `message`, and what to do about it if that was so.
    juce::String afterFFmpegFailure(const juce::String& message);
    // Verify the downloaded ffmpeg binary actually runs on this system.
    // Returns true if ffmpeg -version exits successfully. Result is cached.
    bool validateFFmpegBinary();
    
    // A static method to get the appropriate ffmpeg URL based on platform
    static juce::String getFFmpegURL();
#endif
    
    // Path to the standalone app's settings file (written by CustomStandaloneFilterApp).
    // The file only exists when running as a standalone; when hosted in a DAW
    // this returns the would-be path (which will not exist on disk).
    static juce::File getAppSettingsFile();
    
    bool hasSetSessionStartTime = false;
    bool programCrashedAndUserWantsToReset();
    
    juce::SpinLock audioPlayerListenersLock;
    std::vector<AudioPlayerListener*> audioPlayerListeners;

    osci::BooleanParameter* muteParameter = nullptr;

    osci::MidiManager midiManager;

    std::shared_ptr<osci::Effect> volumeEffect = std::make_shared<osci::SimpleEffect>(
        new osci::EffectParameter(
            "Volume",
            "Controls the volume of the output audio.",
            "volume",
            VERSION_HINT, 1.0, 0.0, 3.0
        )
    );

    std::shared_ptr<osci::Effect> thresholdEffect = std::make_shared<osci::SimpleEffect>(
        new osci::EffectParameter(
            "Threshold",
            "Clips the audio to a maximum value. Applying a harsher threshold results in a more distorted sound.",
            "threshold",
            VERSION_HINT, 1.0, 0.0, 1.0
        )
    );

    std::atomic<double> currentSampleRate = 0.0;
    juce::SpinLock wavParserLock;
    WavParser wavParser{ [this] { return currentSampleRate.load(); } };

    // Apply per-sample volume scaling and optional threshold clipping to a stereo buffer.
    // A threshold at the top of the range leaves the scaled output unclipped.
    void applyVolumeAndThreshold(float* const* channels, int numSamples);

    juce::SpinLock effectsLock;
    VisualiserParameters visualiserParameters;
    RecordingParameters recordingParameters;
    
    osci::AudioBackgroundThreadManager threadManager;
    std::function<void()> haltRecording;

    // When true, processBlock should do minimal work and output silence.
    // Used during offline video rendering so the UI renderer can use CPU/GPU without contention.
    std::atomic<bool> offlineRenderActive { false };
    // Transient legal-notice gate, not a saved or DAW-automatable audio setting.
    // Read-only on the realtime thread; acknowledgement is handled by the editor.
    std::atomic<bool> legalNoticePending { true };
    
    std::atomic<bool> forceDisableBrightnessInput = false;
    std::atomic<bool> forceDisableRgbInput = false;

    // shouldn't be accessed by audio thread, but needs to persist when GUI is closed
    // so should only be accessed by message thread
    juce::String currentProjectFile;
    // Changed since the project was opened, saved or started: the standalone
    // window's title marks it. Set from any thread.
    std::atomic<bool> projectEdited = false;
    
    // Methods to get/set the last opened directory as a global setting
    juce::File getLastOpenedDirectory();
    void setLastOpenedDirectory(const juce::File& directory);

    // Standalone-only: persist and restore currentProjectFile in the project state XML.
    // This allows standalone to "relink" saves to the same project file after restart.
    void saveStandaloneProjectFilePathToXml(juce::XmlElement& xml) const;
    void restoreStandaloneProjectFilePathFromXml(const juce::XmlElement& xml);

    // Recently opened project files (persisted in global settings).
    // This is used for the File > Open Recent menu in both standalone and DAW plugin builds.
    int getNumRecentProjectFiles() const;
    juce::File getRecentProjectFile(int index) const;
    // False for a launch that only renders (from the command line): what it
    // opens and writes isn't added to the recent lists.
    bool remembersFiles = true;
    void addRecentProjectFile(const juce::File& file);
    int createRecentProjectsPopupMenuItems(juce::PopupMenu& menuToAddItemsTo,
                                          int baseItemId,
                                          bool showFullPaths,
                                          bool dontAddNonExistentFiles);

    juce::File applicationFolder = juce::File::getSpecialLocation(juce::File::SpecialLocationType::userApplicationDataDirectory)
#if JUCE_MAC
        .getChildFile("Application Support")
#endif
        .getChildFile("osci-render");
    
    juce::String ffmpegFileName =
#if JUCE_WINDOWS
        "ffmpeg.exe";
#else
        "ffmpeg";
#endif

    osci::LicenseManager licenseManager;
    osci::SettingsStore globalSettings;

    void setAcceptsKeys(bool shouldAcceptKeys) {
        globalSettings.set("acceptsAllKeys", shouldAcceptKeys);
        globalSettings.save();
    }
    bool getAcceptsKeys() {
        return globalSettings.getBool("acceptsAllKeys", juce::JUCEApplicationBase::isStandaloneApp());
    }
    
protected:
    void notifyAudioFileChanged();
    
    bool brightnessEnabled = false;
    bool rgbEnabled = false;

    // Expose flags to GUI thread safely
public:
    bool isBrightnessEnabled() const { return brightnessEnabled; }
    bool isRgbEnabled() const { return rgbEnabled; }
    bool getForceDisableBrightnessInput() const { return forceDisableBrightnessInput.load(); }
    bool getForceDisableRgbInput() const { return forceDisableRgbInput.load(); }

    // A saved osci-render or sosci project, or null where the data isn't one that can be opened.
    static std::unique_ptr<juce::XmlElement> readProject(const void* data, int sizeInBytes);

    void setOfflineRenderActive(bool active) { offlineRenderActive.store(active); }
    bool isOfflineRenderActive() const { return offlineRenderActive.load(); }

    // ValueTree undo support
    juce::UndoManager undoManager;
    juce::ValueTree stateTree { "State" };

    // Tracks which parameter last changed, so we start a new undo transaction
    // only when a different parameter is modified (slider drags coalesce).
    juce::String lastUndoParamId;

    // When true, parameter changes and modulation assignment changes bypass the
    // UndoManager.  Used during preview hover operations.
    bool undoSuppressed = false;

    // When true, parameter setters and modulation methods skip calling
    // beginNewTransaction() so multiple changes coalesce into one transaction.
    bool undoGrouping = false;

    // RAII guard that sets a bool flag to true on construction and false on destruction.
    struct ScopedFlag {
        bool& flag;
        explicit ScopedFlag(bool& f) : flag(f) { flag = true; }
        ~ScopedFlag() { flag = false; }
        ScopedFlag(const ScopedFlag&) = delete;
        ScopedFlag& operator=(const ScopedFlag&) = delete;
    };

    // ValueTree::Listener override — dispatches undo/redo changes to parameters
    void valueTreePropertyChanged(juce::ValueTree& treeWhosePropertyHasChanged, const juce::Identifier& property) override;

protected:
    
    std::vector<osci::BooleanParameter*> booleanParameters;
    std::vector<osci::FloatParameter*> floatParameters;
    std::vector<osci::IntParameter*> intParameters;
    std::vector<std::shared_ptr<osci::Effect>> effects;
    std::vector<std::shared_ptr<osci::Effect>> permanentEffects;

    std::shared_ptr<osci::Effect> getEffect(juce::String id);
    osci::BooleanParameter* getBooleanParameter(juce::String id);
    osci::FloatParameter* getFloatParameter(juce::String id);
    osci::IntParameter* getIntParameter(juce::String id);

    void loadMidiCCState(const juce::XmlElement* xml);
    
    void saveProperties(juce::XmlElement& xml);
    void loadProperties(juce::XmlElement& xml);

    // Loads effects from an <effects> XML element, logging counts of loaded/skipped.
    // Caller must hold effectsLock.
    void loadEffectsFromXml(const juce::XmlElement* effectsXml);
    
    juce::SpinLock propertiesLock;
    std::unordered_map<std::string, std::any> properties;
    
    // File logger for writing diagnostics to the application data folder
    std::unique_ptr<juce::FileLogger> fileLogger;

    juce::RecentlyOpenedFilesList recentProjectFiles;
    juce::RecentlyOpenedFilesList recentRecordingFiles;

    //==============================================================================
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CommonAudioProcessor)

private:
    InternalSampleRateController internalSampleRate;

    void startHeartbeat();
    void stopHeartbeat();
    void timerCallback() override;

    bool heartbeatActive = false;

#if OSCI_PREMIUM
    bool ffmpegValidated = false;
#if OSCI_PREMIUM
    // An FFmpeg this computer had already.
    mutable juce::SpinLock installedFFmpegLock;
    juce::File installedFFmpeg;
#endif
#endif

    // Maps paramID → AudioProcessorParameter* for O(1) lookup in valueTreePropertyChanged
    std::unordered_map<juce::String, juce::AudioProcessorParameter*> paramIdMap;
};
