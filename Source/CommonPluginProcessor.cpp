/*
  ==============================================================================

    This file contains the basic framework code for a JUCE plugin processor.

  ==============================================================================
*/

#include "CommonPluginProcessor.h"
#include "ProductIdentity.h"
#include "CommonPluginEditor.h"
#include "JucewrightAutomation.h"
#include "audio/OutputClip.h"
#include "components/OverlayDialogHelpers.h"
#if OSCI_PREMIUM
#include "video/InstalledFFmpeg.h"
#endif

#include <atomic>
#include <cmath>
#include <mutex>

#if JUCE_MAC || JUCE_LINUX || JUCE_BSD
 #include <execinfo.h>
 #include <fcntl.h>
 #include <signal.h>
 #include <unistd.h>
#endif

namespace
{
    osci::LicenseManager::Config makeLicenseManagerConfig() {
        osci::LicenseManager::Config config;
        config.productSlug = osci::currentProductSlug();
        return config;
    }

#if JUCE_MAC || JUCE_LINUX || JUCE_BSD
    // The log, opened before any crash: a signal handler may not allocate or
    // open files, as the heap may be what broke. Atomic, as a new processor
    // re-points it at the log its FileLogger may just have replaced.
    std::atomic<int> crashLogDescriptor { -1 };
    static_assert(std::atomic<int>::is_always_lock_free, "the signal handler reads the descriptor");

    void writeToCrashLog(int descriptor, const char* text, size_t length) {
        if (::write(descriptor, text, length) < 0) {
            return;
        }
    }

    // Called by JUCE's signal handler with the signal. Only async-signal-safe
    // calls: the stack goes to the log, then the app dies of the signal itself
    // rather than JUCE's SIGKILL, so the OS still writes its crash report.
    void handleCrash(void* context) {
        const auto signum = static_cast<int>(reinterpret_cast<juce::pointer_sized_int>(context));
        const int descriptor = crashLogDescriptor.load();
        if (descriptor >= 0) {
            static constexpr char header[] = "\n==== " JucePlugin_Name " crashed, signal ";
            const char number[] = {static_cast<char>('0' + signum / 10 % 10), static_cast<char>('0' + signum % 10)};
            static constexpr char footer[] = " ====\n";
            writeToCrashLog(descriptor, header, sizeof(header) - 1);
            writeToCrashLog(descriptor, number, sizeof(number));
            writeToCrashLog(descriptor, footer, sizeof(footer) - 1);
            void* frames[128];
            ::backtrace_symbols_fd(frames, ::backtrace(frames, 128), descriptor);
        }
        ::signal(signum, SIG_DFL);
        sigset_t signals;
        sigemptyset(&signals);
        sigaddset(&signals, signum);
        ::pthread_sigmask(SIG_UNBLOCK, &signals, nullptr);
        ::raise(signum);
    }

    // Each processor's FileLogger may trim the log by replacing the file, so
    // every install opens the log afresh and closes the descriptor it replaces;
    // the handler itself is installed once.
    void installCrashHandler(const juce::File& log) {
        const int descriptor = ::open(log.getFullPathName().toRawUTF8(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
        if (descriptor >= 0) {
            const int previous = crashLogDescriptor.exchange(descriptor);
            if (previous >= 0) {
                ::close(previous);
            }
        }
        static std::once_flag installed;
        std::call_once(installed, [] {
            // backtrace() can load a library the first time it runs: not in the handler.
            void* frame[1];
            ::backtrace(frame, 1);
            juce::SystemStats::setApplicationCrashHandler(handleCrash);
        });
    }
#endif
}

//==============================================================================
CommonAudioProcessor::CommonAudioProcessor(const BusesProperties& busesProperties)
#ifndef JucePlugin_PreferredChannelConfigurations
     : AudioProcessor(busesProperties),
       licenseManager (makeLicenseManagerConfig())
#else
     : licenseManager (makeLicenseManagerConfig())
#endif
{

    if (!applicationFolder.exists()) {
        applicationFolder.createDirectory();
    }

    // Set up a global file logger so that juce::Logger::writeToLog() writes to disk
    fileLogger = std::make_unique<juce::FileLogger>(
        applicationFolder.getChildFile(juce::String(JucePlugin_Name) + ".log"),
        "Log started: " + juce::Time::getCurrentTime().toString(true, true, true, true),
        1024 * 1024  // max 1 MB before rotating
    );
    juce::Logger::setCurrentLogger(fileLogger.get());

    // Log startup details so support tickets always have build/runtime context.
    {
        const bool premium =
        #if OSCI_PREMIUM
            true;
        #else
            false;
        #endif
        juce::Logger::writeToLog("==== " + juce::String(JucePlugin_Name) + " starting ====");
        juce::Logger::writeToLog("Version: " + juce::String(JucePlugin_VersionString)
                                 + (premium ? " (Premium)" : " (Free)"));
        juce::Logger::writeToLog("Wrapper: " + juce::String(getWrapperTypeDescription(wrapperType)));
        juce::Logger::writeToLog("JUCE: " + juce::SystemStats::getJUCEVersion());
        juce::String os = juce::SystemStats::getOperatingSystemName();
#if JUCE_LINUX
        // The distribution, which "Linux" alone doesn't say.
        for (const auto& line : juce::StringArray::fromLines(juce::File("/etc/os-release").loadFileAsString())) {
            if (line.startsWith("PRETTY_NAME=")) {
                os << " (" << line.fromFirstOccurrenceOf("=", false, false).unquoted() << ")";
            }
        }
#endif
        juce::Logger::writeToLog("OS: " + os + (juce::SystemStats::isOperatingSystem64Bit() ? " (64-bit)" : " (32-bit)"));
        // The build's architecture: an x86-64 build on an Arm machine runs emulated.
#if JUCE_ARM
        const juce::String architecture = "arm64";
#else
        const juce::String architecture = "x86-64";
#endif
        juce::StringArray cpu { juce::String(juce::SystemStats::getNumCpus()) + " cores" };
        if (juce::SystemStats::getCpuSpeedInMegahertz() > 0) {
            cpu.add(juce::String(juce::SystemStats::getCpuSpeedInMegahertz()) + " MHz");
        }
        cpu.add(architecture + " build");
        const auto cpuModel = juce::SystemStats::getCpuModel().trim();
        juce::Logger::writeToLog("CPU: " + (cpuModel.isNotEmpty() ? cpuModel + " " : juce::String()) + "(" + cpu.joinIntoString(", ") + ")");
        juce::Logger::writeToLog("RAM: " + juce::String(juce::SystemStats::getMemorySizeInMegabytes()) + " MB");
        juce::StringArray device { juce::SystemStats::getDeviceDescription().trim(), juce::SystemStats::getDeviceManufacturer().trim() };
        device.removeEmptyStrings();
        if (!device.isEmpty()) {
            juce::Logger::writeToLog("Device: " + device.joinIntoString(" / "));
        }
        juce::Logger::writeToLog("User: " + juce::SystemStats::getLogonName()
                                 + " @ " + juce::SystemStats::getComputerName()
                                 + " (" + juce::SystemStats::getUserLanguage() + "_"
                                 + juce::SystemStats::getUserRegion() + ")");
    }

    // A standalone app that crashes leaves where it crashed at the end of its
    // log, and the OS its crash report. A plugin leaves crash handling to its
    // host. Not on Windows, where JUCE's handler would end the process before
    // Windows Error Reporting sees the crash.
#if JUCE_MAC || JUCE_LINUX || JUCE_BSD
    if (juce::JUCEApplicationBase::isStandaloneApp()) {
        installCrashHandler(applicationFolder.getChildFile(juce::String(JucePlugin_Name) + ".log"));
    }
#endif

    globalSettings = osci::SettingsStore::forProductGlobals (JucePlugin_Name);
#if OSCI_PREMIUM
    installedFFmpeg = osci::video::installed::remembered(globalSettings);
#endif

    if (juce::JUCEApplicationBase::isStandaloneApp()) {
        osci::Downloader::cleanupDownloadsAsync();
    }

    const auto licenseCacheResult = licenseManager.loadCachedToken();
    if (licenseCacheResult.failed()) {
        juce::Logger::writeToLog ("License cache load failed: " + licenseCacheResult.getErrorMessage());
    }
    const auto licenseStatus = licenseManager.status();
    osci::LegalState legalState;
    const auto legalConfig = osci::makeProductUpdateConfig();
    legalNoticePending.store(!legalState.hasAcknowledged(osci::LegalState::documentsFor(legalConfig.productSlug, legalConfig.currentVersion)));
    if (legalState.hasAcknowledged(osci::LegalState::documentsFor(legalConfig.productSlug, legalConfig.currentVersion))
        && (licenseStatus == osci::LicenseManager::Status::PremiumCachedToken
        || licenseStatus == osci::LicenseManager::Status::ExpiredOffline)) {
        licenseManager.scheduleBackgroundRefresh();
    }

    // Restore internal sample-rate ratio (1.0 = follow device).
    {
#if OSCI_PREMIUM
        internalSampleRate.restoreSavedRatio(globalSettings.getDouble(InternalSampleRateController::settingKey, 1.0));
#else
        internalSampleRate.restoreSavedRatio(1.0);
#endif
    }

    // Restore recently-opened project files (shared across instances).
    recentProjectFiles.setMaxNumberOfItems(10);
    {
        const auto savedRecent = globalSettings.getString("recentProjectFiles");
        if (savedRecent.isNotEmpty())
            recentProjectFiles.restoreFromString(savedRecent);
    }

    recentRecordingFiles.setMaxNumberOfItems(10);
    {
        const auto savedRecordings = globalSettings.getString("recentRecordingFiles");
        if (savedRecordings.isNotEmpty()) {
            recentRecordingFiles.restoreFromString(savedRecordings);
        }
    }

    // locking isn't necessary here because we are in the constructor

    for (auto effect : visualiserParameters.effects) {
        // Only add to effects (for parameter management / save / load).
        // NOT added to permanentEffects — these are animated and modulated
        // exclusively on the renderer thread to avoid data races with the
        // audio thread. They are shader-only effects (no audio processing).
        effects.push_back(effect);
    }

    for (auto effect : visualiserParameters.audioEffects) {
        effects.push_back(effect);
    }

    for (auto parameter : visualiserParameters.booleans) {
        booleanParameters.push_back(parameter);
    }

    for (auto parameter : visualiserParameters.integers) {
        intParameters.push_back(parameter);
    }

    muteParameter = new osci::BooleanParameter("Mute", "mute", VERSION_HINT, false, "Mute audio output");
    booleanParameters.push_back(muteParameter);

    permanentEffects.push_back(volumeEffect);
    permanentEffects.push_back(thresholdEffect);
    effects.push_back(volumeEffect);
    effects.push_back(thresholdEffect);

    wavParser.setLooping(false);
    startHeartbeat();
}

juce::String CommonAudioProcessor::getProductSlug() const
{
    return osci::currentProductSlug();
}

int CommonAudioProcessor::getNumRecentProjectFiles() const
{
    return recentProjectFiles.getNumFiles();
}

juce::File CommonAudioProcessor::getRecentProjectFile(int index) const
{
    return recentProjectFiles.getFile(index);
}

void CommonAudioProcessor::addRecentProjectFile(const juce::File& file)
{
    if (file == juce::File() || !remembersFiles) {
        return;
    }

    recentProjectFiles.addFile(file);

    // Persist to global settings.
    globalSettings.set("recentProjectFiles", recentProjectFiles.toString());
    globalSettings.save();

    // Best-effort: register with OS for native "recent documents" integration (jump lists / dock).
    // This is optional and should be safe across platforms.
    recentProjectFiles.registerRecentFileNatively(file);
}

int CommonAudioProcessor::createRecentProjectsPopupMenuItems(juce::PopupMenu& menuToAddItemsTo,
                                                            int baseItemId,
                                                            bool showFullPaths,
                                                            bool dontAddNonExistentFiles)
{
    if (dontAddNonExistentFiles) {
        const auto before = recentProjectFiles.toString();
        recentProjectFiles.removeNonExistentFiles();
        const auto after = recentProjectFiles.toString();
        if (after != before) {
            globalSettings.set("recentProjectFiles", after);
            globalSettings.save();
        }
    }

    return recentProjectFiles.createPopupMenuItems(menuToAddItemsTo,
                                                   baseItemId,
                                                   showFullPaths,
                                                   dontAddNonExistentFiles,
                                                   nullptr);
}

void CommonAudioProcessor::removeRecentProjectFile(const juce::File& file) {
    recentProjectFiles.removeFile(file);
    globalSettings.set("recentProjectFiles", recentProjectFiles.toString());
    globalSettings.save();
}

void CommonAudioProcessor::clearRecentProjectFiles() {
    recentProjectFiles.clear();
    globalSettings.set("recentProjectFiles", juce::String());
    globalSettings.save();
}

void CommonAudioProcessor::recordingExportCompleted(const juce::File& file) {
    if (file == juce::File()) {
        return;
    }

    if (remembersFiles) {
        recentRecordingFiles.addFile(file);
        globalSettings.set("recentRecordingFiles", recentRecordingFiles.toString());
        globalSettings.save();
    }
    if (globalSettings.getBool("showVideoAfterExport", false)) {
        file.revealToUser();
    }
}

juce::File CommonAudioProcessor::getRecentRecordingFile(int index) const {
    return recentRecordingFiles.getFile(index);
}

int CommonAudioProcessor::createRecentRecordingsPopupMenuItems(juce::PopupMenu& menuToAddItemsTo, int baseItemId) {
    const auto before = recentRecordingFiles.toString();
    recentRecordingFiles.removeNonExistentFiles();
    const auto after = recentRecordingFiles.toString();
    if (after != before) {
        globalSettings.set("recentRecordingFiles", after);
        globalSettings.save();
    }

    return recentRecordingFiles.createPopupMenuItems(menuToAddItemsTo, baseItemId, false, true, nullptr);
}

void CommonAudioProcessor::saveStandaloneProjectFilePathToXml(juce::XmlElement& xml) const
{
    if (!juce::JUCEApplicationBase::isStandaloneApp())
        return;

    xml.setAttribute("projectFilePath", currentProjectFile);
}

std::unique_ptr<juce::XmlElement> CommonAudioProcessor::readProject(const void* data, int sizeInBytes) {
    std::unique_ptr<juce::XmlElement> xml;

    const uint32_t magicXmlNumber = 0x21324356;
    if (sizeInBytes > 8 && juce::ByteOrder::littleEndianInt(data) == magicXmlNumber) {
        // this is a binary xml format
        xml = getXmlFromBinary(data, sizeInBytes);
    } else {
        // this is a text xml format
        xml = juce::XmlDocument::parse(juce::String((const char*)data, sizeInBytes));
    }

    if (xml == nullptr || !xml->hasTagName("project")) {
        juce::Logger::writeToLog("readProject: failed to parse XML from state data");
        return nullptr;
    }

    const auto* version = xml->getChildByName("version");
    if (version != nullptr && version->getAllSubText().startsWith("v1.")) {
        juce::Logger::writeToLog("readProject: ignoring v1.x state format");
        return nullptr;
    }
    return xml;
}

void CommonAudioProcessor::restoreStandaloneProjectFilePathFromXml(const juce::XmlElement& xml)
{
    if (!juce::JUCEApplicationBase::isStandaloneApp())
        return;

    const auto projectPath = xml.getStringAttribute("projectFilePath");
    if (projectPath.isNotEmpty()) {
        const juce::File f(projectPath);
        currentProjectFile = f.existsAsFile() ? f.getFullPathName() : juce::String();
    } else {
        currentProjectFile = juce::String();
    }
}

void CommonAudioProcessor::addAllParameters() {
    for (auto effect : effects) {
        for (auto effectParameter : effect->parameters) {
            auto parameters = effectParameter->getParameters();
            for (auto parameter : parameters) {
                addParameter(parameter);
            }
        }
    }

    for (auto parameter : booleanParameters) {
        addParameter(parameter);
    }

    for (auto parameter : floatParameters) {
        addParameter(parameter);
    }

    for (auto parameter : intParameters) {
        addParameter(parameter);
    }

    // Bind all parameters to the ValueTree for undo/redo support
    stateTree.addListener(this);

    for (auto* param : getParameters()) {
        if (auto* bp = dynamic_cast<osci::BooleanParameter*>(param)) {
            auto* um = isUndoExcluded(bp->paramID) ? nullptr : &undoManager;
            bp->bindToValueTree(stateTree, um, &lastUndoParamId, &undoSuppressed, &undoGrouping);
            paramIdMap[bp->paramID] = bp;
        } else if (auto* ip = dynamic_cast<osci::IntParameter*>(param)) {
            auto* um = isUndoExcluded(ip->paramID) ? nullptr : &undoManager;
            ip->bindToValueTree(stateTree, um, &lastUndoParamId, &undoSuppressed, &undoGrouping);
            paramIdMap[ip->paramID] = ip;
        } else if (auto* fp = dynamic_cast<osci::FloatParameter*>(param)) {
            auto* um = isUndoExcluded(fp->paramID) ? nullptr : &undoManager;
            fp->bindToValueTree(stateTree, um, &lastUndoParamId, &undoSuppressed, &undoGrouping);
            paramIdMap[fp->paramID] = fp;
        }
    }
    undoManager.clearUndoHistory();
    midiManager.setUndoManager(&undoManager, &undoSuppressed, &stateTree);

    // Set MidiManager on all parameters so UI components can auto-discover
    // CC support from the parameter they're bound to — no manual wiring needed.
    for (auto* param : getParameters()) {
        if (auto* fp = dynamic_cast<osci::FloatParameter*>(param))
            fp->midiManager = &midiManager;
        else if (auto* bp = dynamic_cast<osci::BooleanParameter*>(param))
            bp->midiManager = &midiManager;
        else if (auto* ip = dynamic_cast<osci::IntParameter*>(param))
            ip->midiManager = &midiManager;
    }
}

void CommonAudioProcessor::loadMidiCCState(const juce::XmlElement* xml) {
    midiManager.load(xml, [this](const juce::String& paramId) -> osci::MidiManager::ParamBinding {
        if (auto* fp = getFloatParameter(paramId)) {
            auto* ep = dynamic_cast<osci::EffectParameter*>(fp);
            return osci::MidiManager::makeBinding(fp, ep);
        }
        if (auto* ip = getIntParameter(paramId))
            return osci::MidiManager::makeBinding(ip);
        if (auto* bp = getBooleanParameter(paramId))
            return osci::MidiManager::makeBinding(bp);
        return {};
    });
}

void CommonAudioProcessor::valueTreePropertyChanged(juce::ValueTree& treeWhosePropertyHasChanged, const juce::Identifier& property) {
    if (treeWhosePropertyHasChanged != stateTree) return;
    auto it = paramIdMap.find(property.toString());
    if (it == paramIdMap.end()) return;
    auto* param = it->second;
    if (auto* bp = dynamic_cast<osci::BooleanParameter*>(param))
        bp->applyValueFromTree();
    else if (auto* ip = dynamic_cast<osci::IntParameter*>(param))
        ip->applyValueFromTree();
    else if (auto* fp = dynamic_cast<osci::FloatParameter*>(param))
        fp->applyValueFromTree();
}


void CommonAudioProcessor::startHeartbeat() {
    if (!heartbeatActive) {
        startTimer(2000); // 2 seconds
        heartbeatActive = true;
    }
}

void CommonAudioProcessor::stopHeartbeat() {
    if (heartbeatActive) {
        stopTimer();
        heartbeatActive = false;
    }
}

void CommonAudioProcessor::timerCallback() {
    globalSettings.set("lastHeartbeatTime", juce::Time::getCurrentTime().toISO8601(true));
    globalSettings.save();
}

CommonAudioProcessor::~CommonAudioProcessor()
{
    globalSettings.set("endTime", juce::Time::getCurrentTime().toISO8601(true));
    globalSettings.save();
    stopHeartbeat();
    juce::Logger::setCurrentLogger(nullptr);
}

const juce::String CommonAudioProcessor::getName() const {
    return JucePlugin_Name;
}

bool CommonAudioProcessor::acceptsMidi() const {
   #if JucePlugin_WantsMidiInput
    return true;
   #else
    return false;
   #endif
}

bool CommonAudioProcessor::producesMidi() const {
   #if JucePlugin_ProducesMidiOutput
    return true;
   #else
    return false;
   #endif
}

bool CommonAudioProcessor::isMidiEffect() const {
   #if JucePlugin_IsMidiEffect
    return true;
   #else
    return false;
   #endif
}

double CommonAudioProcessor::getTailLengthSeconds() const {
    return 0.0;
}

int CommonAudioProcessor::getNumPrograms() {
    return 1;   // NB: some hosts don't cope very well if you tell them there are 0 programs,
                // so this should be at least 1, even if you're not really implementing programs.
}

int CommonAudioProcessor::getCurrentProgram() {
    return 0;
}

void CommonAudioProcessor::setCurrentProgram(int index) {
}

const juce::String CommonAudioProcessor::getProgramName(int index) {
    return "Default";
}

void CommonAudioProcessor::changeProgramName(int index, const juce::String& newName) {}

void CommonAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    juce::Logger::writeToLog("prepareToPlay: sampleRate=" + juce::String(sampleRate)
        + " samplesPerBlock=" + juce::String(samplesPerBlock)
        + " effects=" + juce::String(effects.size()));
    // Which device a standalone app plays through, for reports of audio problems.
    const auto* holder = juce::JUCEApplicationBase::isStandaloneApp() ? juce::StandalonePluginHolder::getInstance() : nullptr;
    auto* device = holder != nullptr ? holder->deviceManager.getCurrentAudioDevice() : nullptr;
    if (device != nullptr) {
        juce::Logger::writeToLog("Audio device: " + device->getTypeName() + " / " + device->getName()
            + " (" + juce::String(device->getActiveOutputChannels().countNumberOfSetBits()) + " out, "
            + juce::String(device->getActiveInputChannels().countNumberOfSetBits()) + " in, "
            + juce::String(device->getCurrentSampleRate()) + " Hz, buffer " + juce::String(device->getCurrentBufferSizeSamples())
            + ", output latency " + juce::String(device->getOutputLatencyInSamples()) + " samples)");
    }

    const int numChannels = juce::jmax(getTotalNumInputChannels(), getTotalNumOutputChannels(), 1);
    const auto prepared = internalSampleRate.prepare(sampleRate, samplesPerBlock, numChannels, supportsInternalSampleRateOverride());
    const double internalRate = prepared.sampleRate;
    const int internalBlock = prepared.blockSize;
    currentSampleRate.store(internalRate);
    setLatencySamples(prepared.latencySamples);

    for (auto& effect : effects) {
        effect->prepareToPlay(internalRate, internalBlock);
    }

    threadManager.prepare(internalRate, internalBlock);
    prepareToPlayInternal(internalRate, internalBlock);
}

void CommonAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) {
    const int deviceNumSamples = buffer.getNumSamples();
    if (deviceNumSamples <= 0) {
        return;
    }

    if (isSuspended() || legalNoticePending.load(std::memory_order_relaxed)) {
        buffer.clear();
        midi.clear();
        return;
    }

    internalSampleRate.process(buffer, midi, [this](auto& b, auto& m) { processBlockInternal(b, m); });
    afterDeviceRate(buffer);
}

bool CommonAudioProcessor::canSetInternalSampleRateRatio(double ratio) const {
#if OSCI_PREMIUM
    return supportsInternalSampleRateOverride() && internalSampleRate.canSetRatio(ratio);
#else
    return std::abs(ratio - 1.0) < 0.000001;
#endif
}

void CommonAudioProcessor::setInternalSampleRateRatio(double ratio) {
#if !OSCI_PREMIUM
    juce::ignoreUnused(ratio);
    return;
#else
    if (!supportsInternalSampleRateOverride()) {
        return;
    }

    if (!internalSampleRate.setRatio(ratio)) {
        return;
    }

    globalSettings.set(InternalSampleRateController::settingKey, internalSampleRate.getRatio());
    globalSettings.save();

    if (internalSampleRate.hasPreparedDevice()) {
        suspendProcessing(true);
        prepareToPlay(internalSampleRate.getLastDeviceSampleRate(), internalSampleRate.getLastDeviceBlockSize());
        suspendProcessing(false);
    }
#endif
}

void CommonAudioProcessor::setProcessingSampleRate(double rate) {
    if (!supportsInternalSampleRateOverride() || !internalSampleRate.setChosenRate(rate)) { return; }
    if (internalSampleRate.hasPreparedDevice()) {
        suspendProcessing(true);
        prepareToPlay(internalSampleRate.getLastDeviceSampleRate(), internalSampleRate.getLastDeviceBlockSize());
        suspendProcessing(false);
    }
}

void CommonAudioProcessor::releaseResources() {
    // When playback stops, you can use this as an opportunity to free up any
    // spare memory, etc.
}

bool CommonAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    return true;
}

// effectsLock should be held when calling this
std::shared_ptr<osci::Effect> CommonAudioProcessor::getEffect(juce::String id) {
    for (auto& effect : effects) {
        if (effect->getId() == id) {
#if !OSCI_PREMIUM
            // If this is a premium effect and we are not in premium mode, return nullptr
            if (effect->isPremiumOnly()) {
                return nullptr;
            }
#endif
            return effect;
        }
    }
    return nullptr;
}

// Looks up parameters by paramID across all registered parameters, including
// osci::EffectParameter instances owned by individual effects (they are all
// added to paramIdMap in addAllParameters()).
osci::BooleanParameter* CommonAudioProcessor::getBooleanParameter(juce::String id) {
    auto it = paramIdMap.find(id);
    if (it == paramIdMap.end()) return nullptr;
    return dynamic_cast<osci::BooleanParameter*>(it->second);
}

osci::FloatParameter* CommonAudioProcessor::getFloatParameter(juce::String id) {
    auto it = paramIdMap.find(id);
    if (it == paramIdMap.end()) return nullptr;
    return dynamic_cast<osci::FloatParameter*>(it->second);
}

osci::IntParameter* CommonAudioProcessor::getIntParameter(juce::String id) {
    auto it = paramIdMap.find(id);
    if (it == paramIdMap.end()) return nullptr;
    return dynamic_cast<osci::IntParameter*>(it->second);
}

//==============================================================================
bool CommonAudioProcessor::hasEditor() const {
    return true;
}

double CommonAudioProcessor::getSampleRate() {
    return getEffectiveSampleRate();
}

double CommonAudioProcessor::getEffectiveSampleRate() {
    const double sampleRate = currentSampleRate.load();
    return sampleRate > 0.0 ? sampleRate : 192000.0;
}

void CommonAudioProcessor::loadAudioFile(const juce::File& file) {
    auto stream = std::make_unique<juce::FileInputStream>(file);
    if (stream->openedOk()) {
        loadAudioFile(std::move(stream));
    }
}

void CommonAudioProcessor::loadAudioFile(std::unique_ptr<juce::InputStream> stream) {
    if (stream != nullptr) {
        juce::SpinLock::ScopedLockType lock(wavParserLock);
        wavParser.parse(std::move(stream));
        notifyAudioFileChanged();
    }
}

void CommonAudioProcessor::stopAudioFile() {
    juce::SpinLock::ScopedLockType lock(wavParserLock);
    wavParser.close();
    notifyAudioFileChanged();
}

void CommonAudioProcessor::notifyAudioFileChanged() {
    juce::SpinLock::ScopedLockType lock2(audioPlayerListenersLock);
    for (auto listener : audioPlayerListeners) {
        listener->parserChanged();
    }
}

void CommonAudioProcessor::addAudioPlayerListener(AudioPlayerListener* listener) {
    juce::SpinLock::ScopedLockType lock(audioPlayerListenersLock);
    audioPlayerListeners.push_back(listener);
}

void CommonAudioProcessor::removeAudioPlayerListener(AudioPlayerListener* listener) {
    juce::SpinLock::ScopedLockType lock(audioPlayerListenersLock);
    audioPlayerListeners.erase(std::remove(audioPlayerListeners.begin(), audioPlayerListeners.end(), listener), audioPlayerListeners.end());
}

std::any CommonAudioProcessor::getProperty(const std::string& key) {
    juce::SpinLock::ScopedLockType lock(propertiesLock);
    return properties[key];
}

std::any CommonAudioProcessor::getProperty(const std::string& key, std::any defaultValue) {
    juce::SpinLock::ScopedLockType lock(propertiesLock);
    auto it = properties.find(key);
    if (it == properties.end()) {
        properties[key] = defaultValue;
        return defaultValue;
    }
    return it->second;
}

void CommonAudioProcessor::setProperty(const std::string& key, std::any value) {
    juce::SpinLock::ScopedLockType lock(propertiesLock);
    properties[key] = value;
}

void CommonAudioProcessor::loadEffectsFromXml(const juce::XmlElement* effectsXml) {
    if (effectsXml == nullptr) {
        juce::Logger::writeToLog("setStateInformation: no effects section found");
        return;
    }
    int loadedEffects = 0, skippedEffects = 0;
    for (auto effectXml : effectsXml->getChildIterator()) {
        auto id = effectXml->getStringAttribute("id");
        auto effect = getEffect(id);
        if (effect != nullptr) {
            effect->load(effectXml);
            loadedEffects++;
        } else {
            juce::Logger::writeToLog("setStateInformation: unknown effect id '" + id + "', skipping");
            skippedEffects++;
        }
    }
    juce::Logger::writeToLog("setStateInformation: loaded " + juce::String(loadedEffects) + " effects"
        + (skippedEffects > 0 ? ", skipped " + juce::String(skippedEffects) : ""));
}

void CommonAudioProcessor::saveProperties(juce::XmlElement& xml) {
    juce::SpinLock::ScopedLockType lock(propertiesLock);

    auto propertiesXml = xml.createNewChildElement("properties");

    for (auto& property : properties) {
        // A size worked out before its panel was laid out can be NaN: such a value is left unsaved.
        const auto* floatValue = std::any_cast<float>(&property.second);
        const auto* doubleValue = std::any_cast<double>(&property.second);
        if ((floatValue != nullptr && !std::isfinite(*floatValue)) || (doubleValue != nullptr && !std::isfinite(*doubleValue))) {
            continue;
        }
        auto element = propertiesXml->createNewChildElement("property");
        element->setAttribute("key", property.first);
        if (std::any_cast<int>(&property.second) != nullptr) {
            element->setAttribute("type", "int");
            element->setAttribute("value", std::any_cast<int>(property.second));
        } else if (std::any_cast<float>(&property.second) != nullptr) {
            element->setAttribute("type", "float");
            element->setAttribute("value", std::any_cast<float>(property.second));
        } else if (std::any_cast<double>(&property.second) != nullptr) {
            element->setAttribute("type", "double");
            element->setAttribute("value", std::any_cast<double>(property.second));
        } else if (std::any_cast<bool>(&property.second) != nullptr) {
            element->setAttribute("type", "bool");
            element->setAttribute("value", std::any_cast<bool>(property.second));
        } else if (std::any_cast<juce::String>(&property.second) != nullptr) {
            element->setAttribute("type", "string");
            element->setAttribute("value", std::any_cast<juce::String>(property.second));
        } else {
            jassertfalse;
        }
    }
}

void CommonAudioProcessor::loadProperties(juce::XmlElement& xml) {
    juce::SpinLock::ScopedLockType lock(propertiesLock);

    auto propertiesXml = xml.getChildByName("properties");

    if (propertiesXml != nullptr) {
        for (auto property : propertiesXml->getChildIterator()) {
            auto key = property->getStringAttribute("key").toStdString();
            auto type = property->getStringAttribute("type");

            if (type == "int") {
                properties[key] = property->getIntAttribute("value");
            } else if (type == "float") {
                properties[key] = property->getDoubleAttribute("value");
            } else if (type == "double") {
                properties[key] = property->getDoubleAttribute("value");
            } else if (type == "bool") {
                properties[key] = property->getBoolAttribute("value");
            } else if (type == "string") {
                properties[key] = property->getStringAttribute("value");
            } else {
                jassertfalse;
            }
        }
    }
}

juce::File CommonAudioProcessor::getAppSettingsFile()
{
    return osci::SettingsStore::optionsForStandaloneApp (JucePlugin_Name).getDefaultFile();
}

juce::File CommonAudioProcessor::getLastOpenedDirectory()
{
    juce::String savedDir = globalSettings.getString("lastOpenedDirectory");
    if (savedDir.isEmpty())
        return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);

    juce::File dir(savedDir);
    if (dir.exists() && dir.isDirectory())
        return dir;

    return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
}

void CommonAudioProcessor::setLastOpenedDirectory(const juce::File& directory)
{
    if (directory.exists() && directory.isDirectory())
    {
        globalSettings.set("lastOpenedDirectory", directory.getFullPathName());
        globalSettings.save();
    }
}

bool CommonAudioProcessor::programCrashedAndUserWantsToReset() {
    bool userWantsToReset = false;
    if (!hasSetSessionStartTime) {
        juce::String startTime = globalSettings.getString("startTime");
        juce::String endTime = globalSettings.getString("endTime");
        juce::String lastHeartbeat = globalSettings.getString("lastHeartbeatTime");
        // A setting never saved is no time at all: JUCE asserts parsing an empty one.
        const auto parse = [](const juce::String& text) { return text.isEmpty() ? juce::Time() : juce::Time::fromISO8601(text); };
        juce::Time start = parse(startTime);
        juce::Time end = parse(endTime);
        juce::Time heartbeat = parse(lastHeartbeat);
        juce::Time now = juce::Time::getCurrentTime();
        bool heartbeatStale = (now.toMilliseconds() - heartbeat.toMilliseconds()) > 3000;
        if ((startTime.isNotEmpty() && endTime.isNotEmpty()) || (startTime.isNotEmpty() && endTime.isEmpty())) {
            if ((start > end || end == juce::Time()) && heartbeatStale) {
                if (!osci::isJucewrightAutomationLaunch() && juce::MessageManager::getInstance()->isThisTheMessageThread()) {
                    juce::Component dialogOwner;
                    dialogOwner.setLookAndFeel(&PluginLookAndFeel::getSharedInstance());

                    juce::String message = "It appears that " + juce::String(ProjectInfo::projectName) + " did not close properly during your last session. This may indicate a problem with your project or session.";
                    bool userPressedReset = juce::AlertWindow::showOkCancelBox(
                        juce::AlertWindow::WarningIcon,
                        "Possible Crash Detected",
                        message + "\n\nDo you want to reset to a new project, or continue loading your previous session?",
                        "Reset to New Project",
                        "Continue",
                        &dialogOwner,
                        nullptr
                    );
                    if (userPressedReset) {
                        userWantsToReset = true;
                    }
                }
            }
        }
        globalSettings.set("startTime", juce::Time::getCurrentTime().toISO8601(true));
        globalSettings.save();
        hasSetSessionStartTime = true;
    }
    return userWantsToReset;
}

#if OSCI_PREMIUM
juce::String CommonAudioProcessor::getFFmpegURL() {
    juce::String ffmpegURL = juce::String("https://github.com/eugeneware/ffmpeg-static/releases/download/b6.0/") +
#if JUCE_WINDOWS
    #if JUCE_64BIT
        "ffmpeg-win32-x64"
    #elif JUCE_32BIT
        "ffmpeg-win32-ia32"
    #endif
#elif JUCE_MAC
    #if JUCE_ARM
        "ffmpeg-darwin-arm64"
    #elif JUCE_INTEL
        "ffmpeg-darwin-x64"
    #endif
#elif JUCE_LINUX
    #if JUCE_ARM
        #if JUCE_64BIT
            "ffmpeg-linux-arm64"
        #elif JUCE_32BIT
            "ffmpeg-linux-arm"
        #endif
    #elif JUCE_INTEL
        #if JUCE_64BIT
            "ffmpeg-linux-x64"
        #elif JUCE_32BIT
            "ffmpeg-linux-ia32"
        #endif
    #endif
#endif
    + ".gz";

    return ffmpegURL;
}

juce::File CommonAudioProcessor::getFFmpegFile() const {
    const auto own = applicationFolder.getChildFile(ffmpegFileName);
    if (own.existsAsFile()) {
        return own;
    }
    const juce::SpinLock::ScopedLockType lock(installedFFmpegLock);
    return installedFFmpeg != juce::File() ? installedFFmpeg : own;
}

bool CommonAudioProcessor::hasFFmpeg() {
    if (applicationFolder.getChildFile(ffmpegFileName).existsAsFile()) {
        return validateFFmpegBinary();
    }
    const auto found = osci::video::installed::find(globalSettings);
    const juce::SpinLock::ScopedLockType lock(installedFFmpegLock);
    installedFFmpeg = found;
    return found != juce::File();
}

bool CommonAudioProcessor::refuseInstalledFFmpeg() {
    juce::File used;
    {
        const juce::SpinLock::ScopedLockType lock(installedFFmpegLock);
        std::swap(used, installedFFmpeg);
    }
    if (used == juce::File() || applicationFolder.getChildFile(ffmpegFileName).existsAsFile()) {
        return false;
    }
    juce::Logger::writeToLog("FFmpeg on this computer failed, and won't be used again: " + used.getFullPathName());
    osci::video::installed::refuse(globalSettings, used);
    return true;
}

juce::String CommonAudioProcessor::afterFFmpegFailure(const juce::String& message) {
    return refuseInstalledFFmpeg() ? message + "\n\nThis used the FFmpeg already on your computer. Try again and a different one will be used." : message;
}

bool CommonAudioProcessor::validateFFmpegBinary() {
    if (ffmpegValidated)
        return true;

    juce::File ffmpegFile = applicationFolder.getChildFile(ffmpegFileName);
    if (!ffmpegFile.existsAsFile()) {
        juce::Logger::writeToLog("FFmpeg validation: binary not found at " + ffmpegFile.getFullPathName());
        return false;
    }

    juce::Logger::writeToLog("FFmpeg validation: testing binary at " + ffmpegFile.getFullPathName());

    juce::ChildProcess process;
    juce::StringArray args;
    args.add(ffmpegFile.getFullPathName());
    args.add("-version");

    if (!process.start(args)) {
        juce::Logger::writeToLog("FFmpeg validation: failed to start process");
        return false;
    }

    // Read output before waiting to prevent pipe-buffer deadlock
    auto output = process.readAllProcessOutput();
    process.waitForProcessToFinish(5000);
    int exitCode = process.getExitCode();

    if (exitCode != 0) {
        juce::Logger::writeToLog("FFmpeg validation failed with exit code " + juce::String(exitCode));
        if (output.isNotEmpty())
            juce::Logger::writeToLog("FFmpeg output: " + output.substring(0, 500));
    } else {
        // Log just the first line (version string)
        juce::Logger::writeToLog("FFmpeg validated: " + output.upToFirstOccurrenceOf("\n", false, false));
        ffmpegValidated = true;
    }

    return exitCode == 0;
}

bool CommonAudioProcessor::ensureFFmpegExists(std::function<void()> onStart, std::function<void()> onSuccess, const juce::String& question) {
    const auto ffmpegFile = applicationFolder.getChildFile(ffmpegFileName);

    if (ffmpegFile.existsAsFile()) {
        // Verify the binary actually works on this system
        if (!validateFFmpegBinary()) {
            juce::Logger::writeToLog("FFmpeg binary unusable, deleting " + ffmpegFile.getFullPathName());
            ffmpegFile.deleteFile();
#if JUCE_MAC && JUCE_ARM
            // Apple's own FFmpeg builds need macOS 12: another download won't help.
            if (juce::SystemStats::getOperatingSystemType() < juce::SystemStats::MacOS_12) {
                auto editor = dynamic_cast<CommonPluginEditor*>(getActiveEditor());
                osci::showOverlayMessageOrAlert(editor,
                                                "FFmpeg Needs macOS 12",
                                                "On Apple Silicon Macs, macOS 12 (Monterey) or later is required "
                                                "for video recording and video/GIF file import.\n\n"
                                                "Please update your macOS to use these features.",
                                                osci::ErrorOverlay::Icon::Warning,
                                                juce::MessageBoxIconType::WarningIcon,
                                                { 500, 360 },
                                                juce::Justification::centredTop);
                return false;
            }
#endif
            // Damaged or half downloaded: offered as a fresh download below.
        } else {
            if (onSuccess != nullptr) {
                onSuccess();
            }
            return true;
        }
    }

    if (hasFFmpeg()) {
        if (onSuccess != nullptr) {
            onSuccess();
        }
        return true;
    }

    auto editor = dynamic_cast<CommonPluginEditor*>(getActiveEditor());
    if (editor == nullptr) {
        return false; // Editor not found
    }

    juce::String url = getFFmpegURL();
    editor->ffmpegDownloader.setup(url, ffmpegFile);

    editor->ffmpegDownloader.onSuccessfulDownload = [this, onSuccess]() {
        if (onSuccess != nullptr) {
            juce::MessageManager::callAsync(onSuccess);
        }
    };

    auto safeEditor = juce::Component::SafePointer<CommonPluginEditor>(editor);
    juce::MessageManager::callAsync([this, onStart, safeEditor, question] {
        if (safeEditor == nullptr) {
            return;
        }

        osci::showOverlayConfirmationOrAlert(
            safeEditor.getComponent(),
            "FFmpeg Required",
            question,
            "Yes",
            "No",
            [this, onStart, safeEditor] {
                if (safeEditor == nullptr) {
                    return;
                }

                auto* editorComponent = safeEditor.getComponent();
                editorComponent->ffmpegDownloader.setVisible(true);
                editorComponent->ffmpegDownloader.download();
                if (onStart != nullptr) {
                    onStart();
                }
                editorComponent->resized();
            },
            [safeEditor] {
                // What waits for it is let go of.
                if (safeEditor != nullptr) {
                    safeEditor->ffmpegDownloader.onSuccessfulDownload = nullptr;
                }
            },
            osci::ErrorOverlay::Icon::Warning,
            { 460, 280 });
    });

    return false;
}
#endif

void CommonAudioProcessor::applyVolumeAndThreshold(float* const* channels, int numSamples) {
    const float* volBuf = volumeEffect->getAnimatedValuesReadPointer(0, numSamples);
    const float* thrBuf = thresholdEffect->getAnimatedValuesReadPointer(0, numSamples);
    const float volFallback = volumeEffect->getValue();
    const float thrFallback = thresholdEffect->getValue();
    for (int i = 0; i < numSamples; ++i) {
        float vol = volBuf ? volBuf[i] : volFallback;
        float thr = thrBuf ? thrBuf[i] : thrFallback;
        channels[0][i] = osci::applyVolumeAndOptionalClip(channels[0][i], vol, thr);
        channels[1][i] = osci::applyVolumeAndOptionalClip(channels[1][i], vol, thr);
    }
}
