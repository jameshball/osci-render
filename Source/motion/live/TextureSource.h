#pragma once

#include "../model/PlainText.h"
#include <JuceHeader.h>
#include <optional>
#include <vector>

// A live picture: what another app shares (Syphon on macOS, Spout on
// Windows), or a webcam's, traced into beam strokes as it arrives. Like a
// Blender source it is never prepared ahead: its clips draw whatever arrives
// now, and export needs a capture of it.
namespace motion::texture {

inline const juce::String extension = ".texture";
inline const juce::String webcamExtension = ".webcam";
inline const juce::String captureExtension = ".texture-capture";

inline bool isWebcam(const juce::String& extensionOrName) { return extensionOrName.endsWithIgnoreCase(webcamExtension); }
inline bool isSource(const juce::String& extensionOrName) { return extensionOrName.endsWithIgnoreCase(extension) || isWebcam(extensionOrName); }

// What the sharing technology is called here.
inline juce::String technology() {
#if JUCE_MAC
    return "Syphon";
#elif JUCE_WINDOWS
    return "Spout";
#else
    return "Live video";
#endif
}

// The app and the picture it shares, as the source remembers them; or a
// webcam, by its name and its id.
struct Sender {
    juce::String name, application, camera;
    bool operator==(const Sender&) const = default;
    // As people see it: "Composition (Resolume Arena)".
    juce::String describe() const {
        if (application.isEmpty() || application == name) { return name; }
        return name.isEmpty() ? application : name + " (" + application + ")";
    }
};

inline juce::MemoryBlock encode(const Sender& sender) {
    juce::XmlElement root(sender.camera.isNotEmpty() ? "webcam" : "texture-source");
    root.setAttribute("name", sender.name);
    if (sender.camera.isNotEmpty()) {
        root.setAttribute("id", sender.camera);
    } else {
        root.setAttribute("application", sender.application);
    }
    const auto text = root.toString(juce::XmlElement::TextFormat().singleLine().withoutHeader());
    return {text.toRawUTF8(), text.getNumBytesAsUTF8()};
}

inline std::optional<Sender> decode(const juce::MemoryBlock& data) {
    const auto root = juce::parseXML(plainText(data));
    if (root != nullptr && root->hasTagName("webcam") && root->getStringAttribute("id").isNotEmpty()) {
        return Sender {root->getStringAttribute("name"), {}, root->getStringAttribute("id")};
    }
    if (root == nullptr || !root->hasTagName("texture-source")) { return std::nullopt; }
    Sender sender {root->getStringAttribute("name"), root->getStringAttribute("application"), {}};
    if (sender.name.isEmpty() && sender.application.isEmpty()) { return std::nullopt; }
    return sender;
}

// A picture as it comes: four bytes a pixel, rows `stride` bytes apart.
struct Frame {
    const std::uint8_t* pixels = nullptr;
    int width = 0, height = 0;
    std::size_t stride = 0;
    bool bottomUp = false;
    bool blueFirst = false;
};

// A frame of any size in one `outWidth` by `outHeight`, as a video's frames
// are: centred, its shape kept, the rest transparent black. Each pixel averages
// the ones it covers. Or as a webcam's are: filling a square, its longer sides
// cut, and mirrored, so moving left moves left.
inline void fitInto(const Frame& frame, bool webcam, int outWidth, int outHeight, std::vector<std::uint8_t>& out) {
    out.assign(static_cast<std::size_t>(std::max(0, outWidth)) * static_cast<std::size_t>(std::max(0, outHeight)) * 4, 0);
    if (frame.pixels == nullptr || frame.width <= 0 || frame.height <= 0 || out.empty()) { return; }
    const auto least = std::min(frame.width, frame.height);
    const auto width = webcam ? least : frame.width, height = webcam ? least : frame.height;
    const auto across = (frame.width - width) / 2, down = (frame.height - height) / 2;
    const auto scale = std::min(static_cast<double>(outWidth) / width, static_cast<double>(outHeight) / height);
    const auto fittedWidth = std::max(1, static_cast<int>(width * scale));
    const auto fittedHeight = std::max(1, static_cast<int>(height * scale));
    const auto left = (outWidth - fittedWidth) / 2, top = (outHeight - fittedHeight) / 2;
    for (int y = 0; y < fittedHeight; ++y) {
        const auto fromY = y * height / fittedHeight, toY = std::max(fromY + 1, (y + 1) * height / fittedHeight);
        for (int x = 0; x < fittedWidth; ++x) {
            const auto fromX = x * width / fittedWidth, toX = std::max(fromX + 1, (x + 1) * width / fittedWidth);
            // A few samples across the block are enough to average it.
            const auto stepY = std::max(1, (toY - fromY) / 4), stepX = std::max(1, (toX - fromX) / 4);
            std::uint32_t sum[3] {}, count = 0;
            for (int sy = fromY; sy < toY; sy += stepY) {
                const auto row = down + (frame.bottomUp ? height - 1 - sy : sy);
                const auto* pixel = frame.pixels + static_cast<std::size_t>(row) * frame.stride + static_cast<std::size_t>(across + fromX) * 4;
                for (int sx = fromX; sx < toX; sx += stepX, pixel += 4 * stepX) {
                    for (int channel = 0; channel < 3; ++channel) { sum[channel] += pixel[channel]; }
                    ++count;
                }
            }
            const auto column = left + (webcam ? fittedWidth - 1 - x : x);
            auto* target = out.data() + (static_cast<std::size_t>(top + y) * static_cast<std::size_t>(outWidth) + static_cast<std::size_t>(column)) * 4;
            for (int channel = 0; channel < 3; ++channel) { target[frame.blueFirst ? 2 - channel : channel] = static_cast<std::uint8_t>(sum[channel] / std::max<std::uint32_t>(1, count)); }
            // Shared pictures are opaque, whatever alpha their apps leave.
            target[3] = 255;
        }
    }
}
// In a square of `dimension`, as a trace takes it.
inline void fit(const Frame& frame, bool webcam, int dimension, std::vector<std::uint8_t>& out) { fitInto(frame, webcam, dimension, dimension, out); }
}
