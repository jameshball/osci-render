#include "Camera.h"

#if JUCE_MAC
#import <AVFoundation/AVFoundation.h>
#import <Cocoa/Cocoa.h>
#import <CoreMedia/CoreMedia.h>

// Takes a camera's frames on a queue of its own, for as long as `receive` is
// set.
@interface OsciMotionCameraFrames : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate> {
@public
    motion::camera::Receive receive;
    std::atomic<bool> arriving;
}
@end

@implementation OsciMotionCameraFrames
- (void)captureOutput:(AVCaptureOutput*)output didOutputSampleBuffer:(CMSampleBufferRef)sample fromConnection:(AVCaptureConnection*)connection {
    juce::ignoreUnused(output, connection);
    auto* pixels = CMSampleBufferGetImageBuffer(sample);
    if (pixels == nullptr || CVPixelBufferLockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) { return; }
    arriving.store(true);
    if (receive) {
        receive({static_cast<const std::uint8_t*>(CVPixelBufferGetBaseAddress(pixels)), static_cast<int>(CVPixelBufferGetWidth(pixels)),
            static_cast<int>(CVPixelBufferGetHeight(pixels)), CVPixelBufferGetBytesPerRow(pixels)});
    }
    CVPixelBufferUnlockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly);
}
@end

namespace motion::camera {
namespace {
juce::String text(NSString* string) { return string != nil ? juce::String::fromUTF8([string UTF8String]) : juce::String(); }

NSArray<AVCaptureDevice*>* captureDevices() {
    if (@available(macOS 10.15, *)) {
        NSMutableArray<AVCaptureDeviceType>* types = [NSMutableArray arrayWithObject: AVCaptureDeviceTypeBuiltInWideAngleCamera];
        if (@available(macOS 14.0, *)) {
            [types addObject: AVCaptureDeviceTypeExternal];
            [types addObject: AVCaptureDeviceTypeContinuityCamera];
        } else {
            JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE("-Wdeprecated-declarations")
            [types addObject: AVCaptureDeviceTypeExternalUnknown];
            JUCE_END_IGNORE_WARNINGS_GCC_LIKE
        }
        return [[AVCaptureDeviceDiscoverySession discoverySessionWithDeviceTypes: types mediaType: AVMediaTypeVideo position: AVCaptureDevicePositionUnspecified] devices];
    }
    JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE("-Wdeprecated-declarations")
    return [AVCaptureDevice devicesWithMediaType: AVMediaTypeVideo];
    JUCE_END_IGNORE_WARNINGS_GCC_LIKE
}

// Everything slow (opening, starting, stopping) happens on `queue`, one thing
// after another; frames come on another.
class MacStream final : public Stream {
public:
    MacStream(const juce::String& device, Receive receive) : held(std::make_shared<Held>()) {
        held->unique = device;
        held->frames = [[OsciMotionCameraFrames alloc] init];
        held->frames->receive = std::move(receive);
        held->frames->arriving.store(false);
        held->queue = dispatch_queue_create("com.jameshball.osci-motion.camera", DISPATCH_QUEUE_SERIAL);
        held->frameQueue = dispatch_queue_create("com.jameshball.osci-motion.camera-frames", DISPATCH_QUEUE_SERIAL);
        auto permitted = AVAuthorizationStatusAuthorized;
        if (@available(macOS 10.14, *)) { permitted = [AVCaptureDevice authorizationStatusForMediaType: AVMediaTypeVideo]; }
        if (permitted == AVAuthorizationStatusAuthorized) {
            start(held);
        } else if (permitted == AVAuthorizationStatusNotDetermined) {
            held->state.store(State::asking);
            if (@available(macOS 10.14, *)) {
                // Asked and answered whenever: this may have gone by then.
                auto waiting = held;
                [AVCaptureDevice requestAccessForMediaType: AVMediaTypeVideo completionHandler: ^(BOOL granted) {
                    if (granted) {
                        waiting->state.store(State::starting);
                        start(waiting);
                    } else {
                        waiting->state.store(State::refused);
                    }
                }];
            }
        } else {
            held->state.store(State::refused);
        }
    }
    ~MacStream() override {
        held->gone.store(true);
        // No frame is part way through, and none comes after.
        dispatch_sync(held->frameQueue, ^{ held->frames->receive = nullptr; });
        auto closing = held;
        dispatch_async(held->queue, ^{ closing->close(); });
    }

    State state() const override {
        const auto now = held->state.load();
        if (now != State::running && now != State::starting) { return now; }
        // The lid over it, or nothing yet from it.
        if (held->asleep()) { return State::asleep; }
        return held->frames->arriving.load() ? State::running : State::starting;
    }

private:
    struct Held {
        juce::String unique;
        std::atomic<State> state {State::starting};
        std::atomic<bool> gone {false};
        OsciMotionCameraFrames* frames = nil;
        dispatch_queue_t queue = nullptr, frameQueue = nullptr;
        AVCaptureSession* session = nil;
        NSMutableArray* observers = nil;
        // Set once, by `queue`, before anything reads it.
        std::atomic<AVCaptureDevice*> device {nil};

        ~Held() {
            [frames release];
            dispatch_release(queue);
            dispatch_release(frameQueue);
        }
        bool asleep() const {
            auto* camera = device.load();
            return camera != nil && [camera isSuspended];
        }
        void close() {
            for (id observer in observers) { [[NSNotificationCenter defaultCenter] removeObserver: observer]; }
            [observers release];
            observers = nil;
            [session stopRunning];
            [session release];
            session = nil;
            [device.exchange(nil) release];
        }
    };

    static void start(std::shared_ptr<Held> held) {
        dispatch_async(held->queue, ^{
            @autoreleasepool {
                if (!held->gone.load()) { open(held); }
            }
        });
    }
    static void open(const std::shared_ptr<Held>& held) {
        auto* device = [AVCaptureDevice deviceWithUniqueID: [NSString stringWithUTF8String: held->unique.toRawUTF8()]];
        if (device == nil) {
            held->state.store(State::unplugged);
            return;
        }
        NSError* error = nil;
        auto* input = [AVCaptureDeviceInput deviceInputWithDevice: device error: &error];
        if (input == nil) {
            const auto used = error != nil && [[error domain] isEqualToString: AVFoundationErrorDomain]
                && ([error code] == AVErrorDeviceInUseByAnotherApplication || [error code] == AVErrorDeviceAlreadyUsedByAnotherSession);
            held->state.store(used ? State::busy : State::failed);
            return;
        }
        auto* session = [[AVCaptureSession alloc] init];
        [session beginConfiguration];
        auto* output = [[[AVCaptureVideoDataOutput alloc] init] autorelease];
        [output setVideoSettings: @{(NSString*) kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA)}];
        [output setAlwaysDiscardsLateVideoFrames: YES];
        [output setSampleBufferDelegate: held->frames queue: held->frameQueue];
        if (![session canAddInput: input] || ![session canAddOutput: output]) {
            [session release];
            held->state.store(State::failed);
            return;
        }
        [session addInput: input];
        [session addOutput: output];
        // As much as a trace can use, and no more to shrink. Asked once the
        // camera is in it: without one, a session says yes to any size.
        for (NSString* preset in @[AVCaptureSessionPreset1280x720, AVCaptureSessionPreset640x480, AVCaptureSessionPresetHigh]) {
            if ([session canSetSessionPreset: preset]) {
                [session setSessionPreset: preset];
                break;
            }
        }
        [session commitConfiguration];
        held->session = session;
        held->device.store([device retain]);
        held->observers = [[NSMutableArray alloc] init];
        // They may be told after this has gone.
        std::weak_ptr<Held> weak = held;
        const auto on = [&](NSNotificationName name, id object, State state) {
            // The block's own copies: it outlives this.
            const auto whose = weak;
            const auto then = state;
            [held->observers addObject: [[NSNotificationCenter defaultCenter] addObserverForName: name object: object queue: nil usingBlock: ^(NSNotification*) {
                const auto still = whose.lock();
                if (still != nullptr) { still->state.store(then); }
            }]];
        };
        on(AVCaptureDeviceWasDisconnectedNotification, device, State::unplugged);
        on(AVCaptureSessionRuntimeErrorNotification, session, State::failed);
        [session startRunning];
        auto expected = State::starting;
        held->state.compare_exchange_strong(expected, State::running);
    }

    const std::shared_ptr<Held> held;
};

class MacSystem final : public System {
public:
    std::vector<Device> devices() override {
        std::vector<Device> result;
        @autoreleasepool {
            for (AVCaptureDevice* device in captureDevices()) { result.push_back({text([device localizedName]), text([device uniqueID])}); }
        }
        return result;
    }
    std::unique_ptr<Stream> open(const juce::String& id, Receive receive) override { return std::make_unique<MacStream>(id, std::move(receive)); }
    void showPermissionSettings() override {
        [[NSWorkspace sharedWorkspace] openURL: [NSURL URLWithString: @"x-apple.systempreferences:com.apple.preference.security?Privacy_Camera"]];
    }
};
}

System& System::native() {
    static MacSystem system;
    return system;
}
}
#endif
