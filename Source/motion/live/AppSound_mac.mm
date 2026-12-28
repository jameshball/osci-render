#include "AppSound.h"

#if JUCE_MAC && JUCE_MODULE_AVAILABLE_osci_audio_devices
#include <osci_audio_devices/osci_audio_devices.h>
#import <AppKit/AppKit.h>
#import <CoreAudio/AudioHardwareTapping.h>
#import <CoreAudio/CATapDescription.h>
#import <CoreAudio/CoreAudio.h>
#include <algorithm>
#include <set>

namespace motion::soundinput::apps {
namespace {
constexpr AudioObjectPropertyElement mainElement = 0;

template <typename Value>
bool read(AudioObjectID object, AudioObjectPropertySelector selector, Value& value) {
    const AudioObjectPropertyAddress address {selector, kAudioObjectPropertyScopeGlobal, mainElement};
    UInt32 size = sizeof(Value);
    return AudioObjectGetPropertyData(object, &address, 0, nullptr, &size, &value) == noErr;
}
juce::String readText(AudioObjectID object, AudioObjectPropertySelector selector) {
    CFStringRef text = nullptr;
    if (!read(object, selector, text) || text == nullptr) { return {}; }
    const auto result = juce::String::fromCFString(text);
    CFRelease(text);
    return result;
}
std::vector<AudioObjectID> processes() {
    const AudioObjectPropertyAddress address {kAudioHardwarePropertyProcessObjectList, kAudioObjectPropertyScopeGlobal, mainElement};
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &address, 0, nullptr, &size) != noErr) { return {}; }
    std::vector<AudioObjectID> found(size / sizeof(AudioObjectID));
    if (found.empty() || AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, nullptr, &size, found.data()) != noErr) { return {}; }
    found.resize(size / sizeof(AudioObjectID));
    return found;
}
// The app people know a process by: a browser plays through helpers of its own.
juce::String appOf(const juce::String& process) {
    if (process.startsWith("com.apple.WebKit.")) { return "com.apple.Safari"; }
    for (NSRunningApplication* app in [[NSWorkspace sharedWorkspace] runningApplications]) {
        if ([app activationPolicy] == NSApplicationActivationPolicyProhibited || [app bundleIdentifier] == nil) { continue; }
        const auto bundle = juce::String::fromUTF8([[app bundleIdentifier] UTF8String]);
        if (process == bundle || process.startsWith(bundle + ".")) { return bundle; }
    }
    return process;
}
juce::String nameOf(const juce::String& bundle) {
    for (NSRunningApplication* app in [NSRunningApplication runningApplicationsWithBundleIdentifier: [NSString stringWithUTF8String: bundle.toRawUTF8()]]) {
        if ([app localizedName] != nil) { return juce::String::fromUTF8([[app localizedName] UTF8String]); }
    }
    return bundle.fromLastOccurrenceOf(".", false, false);
}
bool isOurs(AudioObjectID process) {
    pid_t id = -1;
    return read(process, kAudioProcessPropertyPID, id) && id == [[NSProcessInfo processInfo] processIdentifier];
}

// A tap on what the computer plays, leaving out all but what's wanted, read
// through a device of its own that has nothing else on it and nobody else sees.
API_AVAILABLE(macos(14.2)) class TapStream final : public Stream, private juce::Timer {
public:
    TapStream(juce::String wanted, Receive receiver) : id(std::move(wanted)), receive(std::move(receiver)) {
        using Permission = ProcessAudioPermissions::AudioCapturePermissionStatus;
        const auto permitted = ProcessAudioPermissions::getAudioCapturePermissionStatus();
        if (permitted == Permission::authorized) {
            start();
        } else if (permitted == Permission::denied) {
            now.store(State::refused);
        } else {
            now.store(State::asking);
            const auto asked = ProcessAudioPermissions::requestAudioCapturePermission([self = juce::WeakReference<TapStream>(this)](bool granted) {
                if (self == nullptr) { return; }
                if (granted) { self->start(); } else { self->now.store(State::refused); }
            });
            if (!asked) { now.store(State::failed); }
        }
    }
    ~TapStream() override {
        stopTimer();
        close();
    }
    State state() const override { return now.load(); }

private:
    void start() {
        @autoreleasepool {
            now.store(State::starting);
            known = processes();
            leftOut = unwanted();
            description = [[CATapDescription alloc] initStereoGlobalTapButExcludeProcesses: numbers(leftOut)];
            [description setUUID: [NSUUID UUID]];
            [description setMuteBehavior: CATapUnmuted];
            [description setPrivate: YES];
            [description setName: @"osci-motion"];
            if (AudioHardwareCreateProcessTap(description, &tap) != noErr) { return fail(); }
            AudioStreamBasicDescription format {};
            if (!read(tap, kAudioTapPropertyFormat, format) || !(format.mSampleRate > 0)) { return fail(); }
            rate = format.mSampleRate;
            NSDictionary* parts = @{
                @(kAudioAggregateDeviceNameKey): @"osci-motion listening",
                @(kAudioAggregateDeviceUIDKey): [[NSUUID UUID] UUIDString],
                @(kAudioAggregateDeviceIsPrivateKey): @YES,
                @(kAudioAggregateDeviceIsStackedKey): @NO,
                // Otherwise starting waits for the app to make a sound.
                @(kAudioAggregateDeviceTapAutoStartKey): @NO,
                @(kAudioAggregateDeviceSubDeviceListKey): @[],
                @(kAudioAggregateDeviceTapListKey): @[@{@(kAudioSubTapUIDKey): [[description UUID] UUIDString], @(kAudioSubTapDriftCompensationKey): @YES}]
            };
            if (AudioHardwareCreateAggregateDevice((__bridge CFDictionaryRef) parts, &device) != noErr) { return fail(); }
            if (AudioDeviceCreateIOProcID(device, heard, this, &reader) != noErr || AudioDeviceStart(device, reader) != noErr) { return fail(); }
            // Apps that start to play while this listens are left out too.
            startTimer(500);
        }
    }
    void fail() {
        close();
        now.store(State::failed);
    }
    void close() {
        if (reader != nullptr) {
            AudioDeviceStop(device, reader);
            AudioDeviceDestroyIOProcID(device, reader);
            reader = nullptr;
        }
        if (device != kAudioObjectUnknown) { AudioHardwareDestroyAggregateDevice(device); }
        if (tap != kAudioObjectUnknown) { AudioHardwareDestroyProcessTap(tap); }
        device = tap = kAudioObjectUnknown;
#if !__has_feature(objc_arc)
        [description release];
#endif
        description = nil;
    }
    // Every process but the wanted app's; osci-motion's own always.
    std::set<AudioObjectID> unwanted() const {
        std::set<AudioObjectID> result;
        const auto wanted = id.fromFirstOccurrenceOf("|", false, false);
        for (const auto process : processes()) {
            if (isOurs(process) || (id != everything && appOf(readText(process, kAudioProcessPropertyBundleID)) != wanted)) { result.insert(process); }
        }
        return result;
    }
    static NSArray<NSNumber*>* numbers(const std::set<AudioObjectID>& objects) {
        NSMutableArray<NSNumber*>* result = [NSMutableArray array];
        for (const auto object : objects) { [result addObject: @(object)]; }
        return result;
    }
    void timerCallback() override {
        @autoreleasepool {
            auto running = processes();
            if (running == known || description == nil) { return; }
            known = std::move(running);
            auto next = unwanted();
            if (next == leftOut) { return; }
            leftOut = std::move(next);
            [description setProcesses: numbers(leftOut)];
            const AudioObjectPropertyAddress address {kAudioTapPropertyDescription, kAudioObjectPropertyScopeGlobal, mainElement};
            AudioObjectSetPropertyData(tap, &address, 0, nullptr, sizeof(description), &description);
        }
    }
    static OSStatus heard(AudioObjectID, const AudioTimeStamp*, const AudioBufferList* input, const AudioTimeStamp*, AudioBufferList*, const AudioTimeStamp*, void* context) {
        static_cast<TapStream*>(context)->take(*input);
        return noErr;
    }
    // Its own thread: one buffer of both sides together, or one of each.
    void take(const AudioBufferList& input) {
        if (input.mNumberBuffers == 0) { return; }
        now.store(State::running, std::memory_order_relaxed);
        std::array<const float*, 2> sides {};
        const auto& first = input.mBuffers[0];
        const auto channels = static_cast<int>(first.mNumberChannels);
        if (first.mData == nullptr || channels <= 0) { return; }
        const auto frames = static_cast<int>(first.mDataByteSize / sizeof(float)) / channels;
        const auto* samples = static_cast<const float*>(first.mData);
        if (channels == 1) {
            sides = {samples, input.mNumberBuffers > 1 ? static_cast<const float*>(input.mBuffers[1].mData) : samples};
            receive(sides.data(), 2, frames, rate);
            return;
        }
        for (int from = 0; from < frames; from += most) {
            const auto count = std::min(most, frames - from);
            for (int frame = 0; frame < count; ++frame) {
                for (std::size_t side = 0; side < 2; ++side) { apart[side][static_cast<std::size_t>(frame)] = samples[static_cast<std::size_t>((from + frame) * channels) + side]; }
            }
            sides = {apart[0].data(), apart[1].data()};
            receive(sides.data(), 2, count, rate);
        }
    }

    static constexpr int most = 4096;
    const juce::String id;
    const Receive receive;
    std::array<std::array<float, most>, 2> apart {};
    std::atomic<State> now {State::starting};
    std::set<AudioObjectID> leftOut;
    // Those there were when that was last worked out.
    std::vector<AudioObjectID> known;
    CATapDescription* description = nil;
    AudioObjectID tap = kAudioObjectUnknown, device = kAudioObjectUnknown;
    AudioDeviceIOProcID reader = nullptr;
    double rate = 48000;
    JUCE_DECLARE_WEAK_REFERENCEABLE(TapStream)
};
}

bool available() { return ProcessAudioPermissions::isProcessTapAvailable(); }
std::vector<Device> playing() {
    std::vector<Device> result;
    if (!available()) { return result; }
    @autoreleasepool {
        if (@available(macOS 14.2, *)) {
            for (const auto process : processes()) {
                UInt32 sounding = 0;
                if (isOurs(process) || !read(process, kAudioProcessPropertyIsRunningOutput, sounding) || sounding == 0) { continue; }
                const auto app = appOf(readText(process, kAudioProcessPropertyBundleID));
                if (app.isEmpty() || std::any_of(result.begin(), result.end(), [&](const auto& each) { return each.id == appPrefix + app; })) { continue; }
                result.push_back({nameOf(app), appPrefix + app});
            }
        }
    }
    std::sort(result.begin(), result.end(), [](const auto& one, const auto& other) { return one.name.compareNatural(other.name) < 0; });
    return result;
}
std::unique_ptr<Stream> open(const juce::String& id, Receive receive) {
    if (@available(macOS 14.2, *)) { return std::make_unique<TapStream>(id, std::move(receive)); }
    return nullptr;
}
void showPermissionSettings() {
    [[NSWorkspace sharedWorkspace] openURL: [NSURL URLWithString: @"x-apple.systempreferences:com.apple.preference.security?Privacy_AudioCapture"]];
}
}
#endif
