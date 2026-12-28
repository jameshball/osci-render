#pragma once

#include "../render/ClipBlends.h"
#include "MotionStyle.h"
#include <vector>

// The curves the timeline draws where clips come and go: into one another, or
// out of nothing and back to it.
namespace motion::ui::curve {
inline constexpr int steps = 24;

// How far through it is over `area`: rising from its foot to its top, or
// falling from its top to its foot.
inline std::vector<juce::Point<float>> through(juce::Rectangle<float> area, bool rising = true, int count = steps) {
    std::vector<juce::Point<float>> points;
    points.reserve(static_cast<std::size_t>(count) + 1);
    for (int step = 0; step <= count; ++step) {
        const auto along = static_cast<float>(step) / static_cast<float>(count);
        const auto risen = area.getHeight() * static_cast<float>(easeBlend(rising ? along : 1 - along));
        points.emplace_back(area.getX() + area.getWidth() * along, area.getBottom() - risen);
    }
    return points;
}

inline juce::Path path(const std::vector<juce::Point<float>>& points) {
    juce::Path made;
    made.startNewSubPath(points.front());
    for (const auto& point : points) { made.lineTo(point); }
    return made;
}

inline bool isOn(const std::vector<juce::Point<float>>& points, juce::Point<int> position) {
    for (std::size_t index = 1; index < points.size(); ++index) {
        juce::Point<float> nearest;
        if (juce::Line<float>(points[index - 1], points[index]).getDistanceFromPoint(position.toFloat(), nearest) <= 5.0f) { return true; }
    }
    return false;
}

// What a clip or a blend fills of its row.
inline juce::Rectangle<float> drawnIn(juce::Rectangle<int> bounds) { return bounds.toFloat().reduced(1, 3); }

inline void paintHandle(juce::Graphics& g, juce::Point<float> at) { g.fillEllipse(juce::Rectangle<float>(6, 6).withCentre(at)); }

// The line itself: quiet at rest, and with a handle at either end once it's
// under the pointer or chosen.
inline void paint(juce::Graphics& g, juce::Rectangle<float> bounds, bool rising, bool chosen, bool hovered, float opacity) {
    const auto points = through(bounds.reduced(0, 1), rising);
    const auto colour = chosen ? style::accent() : juce::Colours::white;
    if (chosen || hovered) {
        g.setColour(colour.withAlpha(opacity));
        paintHandle(g, points.front());
        paintHandle(g, points.back());
    } else if (bounds.getWidth() < 5) {
        g.setColour(colour.withAlpha(.7f * opacity));
    } else {
        // It leaves the clips' edges gently.
        juce::ColourGradient gradient(colour.withAlpha(0.0f), bounds.getX(), 0, colour.withAlpha(0.0f), bounds.getRight(), 0, false);
        gradient.addColour(rising ? .3 : .25, colour.withAlpha(.8f * opacity));
        gradient.addColour(rising ? .75 : .7, colour.withAlpha(.8f * opacity));
        g.setGradientFill(gradient);
    }
    g.strokePath(path(points), juce::PathStrokeType(chosen || hovered ? 2.0f : 1.25f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

// How much of the row is filled under it at `x`.
inline float filledAt(juce::Rectangle<float> bounds, bool rising, float x) {
    const auto along = bounds.getWidth() > 0 ? (x - bounds.getX()) / bounds.getWidth() : 1.0f;
    return bounds.getHeight() * static_cast<float>(easeBlend(rising ? along : 1 - along));
}

// How it comes or goes, in the corner above it, where that is clear of it.
inline void paintKind(juce::Graphics& g, juce::Rectangle<float> bounds, bool rising, const juce::String& kind, float opacity) {
    g.setFont(style::caption());
    const auto width = juce::TextLayout::getStringWidth(g.getCurrentFont(), kind) + 6;
    if (filledAt(bounds, rising, rising ? bounds.getX() + width : bounds.getRight() - width) > bounds.getHeight() - 11) { return; }
    g.setColour(juce::Colours::white.withAlpha(.8f * std::max(opacity, .6f)));
    const auto area = bounds.withHeight(14);
    g.drawText(kind, rising ? area.withTrimmedLeft(6) : area.withTrimmedRight(6), rising ? juce::Justification::centredLeft : juce::Justification::centredRight, false);
}

// About two beats, or a second in a project that isn't in time.
inline double usualSeconds(const Project& project, double at) {
    if (project.timeDisplay != TimeDisplay::beats) { return 1.0; }
    const auto tempo = project.tempo();
    const auto beat = tempo.beats(at);
    return tempo.seconds(beat + 1) - tempo.seconds(std::max(0.0, beat - 1));
}
}
