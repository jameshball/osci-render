#pragma once

#include <JuceHeader.h>
#include <unordered_map>
#include <vector>

namespace motion::ui {
// The Scene's lines, stroked a colour at a time. The time one path takes grows
// far faster than its lines do (a wireframe of 20,000 faces took seconds), so
// a colour with a great many is stroked in short pieces, on a layer of its
// own: where they cross they are no brighter, as in one path.
class SceneLines {
public:
    // The most lines in one path, and how many are in each piece past that.
    static constexpr int whole = 1024, piece = 64;

    // Opacity is rounded to 1/64, which can't be seen but keeps the colours
    // few.
    void add(juce::Line<float> line, juce::Colour colour) {
        const auto alpha = static_cast<juce::uint8>(juce::roundToInt(colour.getFloatAlpha() * 63.0f) * 255 / 63);
        auto& of = colours[colour.withAlpha(alpha).getARGB()];
        const auto at = static_cast<std::size_t>(of.count++ / piece);
        if (at == of.pieces.size()) { of.pieces.emplace_back(); }
        of.pieces[at].startNewSubPath(line.getStart());
        of.pieces[at].lineTo(line.getEnd());
    }

    // Strokes and empties them. What a colour is kept in stays while it is
    // still drawn, so steady redraws don't allocate.
    void stroke(juce::Graphics& g, float thickness) {
        const juce::PathStrokeType stroke(thickness);
        for (auto entry = colours.begin(); entry != colours.end();) {
            auto& [argb, of] = *entry;
            if (of.count == 0) {
                entry = colours.erase(entry);
                continue;
            }
            const juce::Colour colour(argb);
            const auto used = static_cast<std::size_t>((of.count + piece - 1) / piece);
            if (of.count <= whole) {
                for (std::size_t i = 1; i < used; ++i) { of.pieces[0].addPath(of.pieces[i]); }
                g.setColour(colour);
                g.strokePath(of.pieces[0], stroke);
            } else {
                const auto layered = colour.getAlpha() < 255;
                if (layered) { g.beginTransparencyLayer(colour.getFloatAlpha()); }
                g.setColour(colour.withAlpha(1.0f));
                for (std::size_t i = 0; i < used; ++i) { g.strokePath(of.pieces[i], stroke); }
                if (layered) { g.endTransparencyLayer(); }
            }
            for (std::size_t i = 0; i < used; ++i) { of.pieces[i].clear(); }
            of.count = 0;
            ++entry;
        }
    }

private:
    struct Lines {
        std::vector<juce::Path> pieces;
        int count = 0;
    };
    std::unordered_map<juce::uint32, Lines> colours;
};
}
