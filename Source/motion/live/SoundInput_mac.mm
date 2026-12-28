#include "SoundInput.h"

#if JUCE_MAC
#import <AVFoundation/AVFoundation.h>
#import <AppKit/AppKit.h>

namespace motion::soundinput {
State mayListen(std::function<void(bool)> answered) {
    if (@available(macOS 10.14, *)) {
        const auto permitted = [AVCaptureDevice authorizationStatusForMediaType: AVMediaTypeAudio];
        if (permitted == AVAuthorizationStatusNotDetermined) {
            [AVCaptureDevice requestAccessForMediaType: AVMediaTypeAudio completionHandler: ^(BOOL granted) {
                const auto given = granted == YES;
                juce::MessageManager::callAsync([answered, given] { answered(given); });
            }];
            return State::asking;
        }
        if (permitted != AVAuthorizationStatusAuthorized) { return State::refused; }
    }
    return State::running;
}
void showListeningSettings() {
    [[NSWorkspace sharedWorkspace] openURL: [NSURL URLWithString: @"x-apple.systempreferences:com.apple.preference.security?Privacy_Microphone"]];
}
}
#endif
