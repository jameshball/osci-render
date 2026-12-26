#pragma once

#include "../MotionProcessor.h"
#include "MotionStyle.h"
#include "ScrubField.h"
#include "TileGrid.h"
#include <functional>

namespace motion::ui::pictures {
// How one clip becomes the next, as a ring and a star: part way between
// them, one over the other, or one rubbed out as the other is drawn.
inline Picture blendPicture(BlendKind kind) {
    constexpr int steps = 100;
    const auto turn = [](int step) { return juce::MathConstants<float>::twoPi * static_cast<float>(step) / steps; };
    const auto ring = [&](int step) { return juce::Point<float>(std::sin(turn(step)), -std::cos(turn(step))) * .92f; };
    const auto star = [&](int step) {
        const auto along = static_cast<float>(step) / 10.0f;
        const auto corner = static_cast<int>(along);
        const auto at = [](int index) {
            const auto angle = juce::MathConstants<float>::pi * static_cast<float>(index) / 5;
            return juce::Point<float>(std::sin(angle), -std::cos(angle)) * (index % 2 == 0 ? 1.0f : .42f);
        };
        return at(corner) + (at(corner + 1) - at(corner)) * (along - static_cast<float>(corner));
    };
    const auto trace = [](juce::Path& path, int from, int to, auto&& point) {
        for (int step = from; step <= to; ++step) {
            if (step == from) { path.startNewSubPath(point(step)); } else { path.lineTo(point(step)); }
        }
    };
    Picture picture;
    if (kind == BlendKind::morph) {
        trace(picture.context, 0, steps, ring);
        trace(picture.lines, 0, steps, [&](int step) { return ring(step) + (star(step) - ring(step)) * .62f; });
    } else if (kind == BlendKind::fade) {
        trace(picture.context, 0, steps, ring);
        trace(picture.lines, 0, steps, star);
    } else {
        trace(picture.lines, steps * 6 / 10, steps, ring);
        trace(picture.lines, 0, steps * 6 / 10, star);
    }
    return picture;
}
}

// Properties for a blend selected on the timeline: how the first clip becomes
// the second, and for a morph how finely it breaks up. When it happens, and
// for how long, is the clips' overlap, set by dragging its edges.
class MotionBlendPanel final : public juce::Component {
public:
    explicit MotionBlendPanel(MotionProcessor& owner) : processor(owner) {
        setName("Blend settings");
        addAndMakeVisible(kinds);
        kinds.setCompact(62, 0, 0);
        kinds.onClick = [this](std::size_t index) {
            auto blend = current();
            blend.kind = static_cast<motion::BlendKind>(index);
            apply(blend);
        };
        motion::style::inspector::styleCaption(piecesCaption, "Pieces");
        piecesCaption.setBorderSize({});
        addChildComponent(piecesCaption);
        motion::style::inspector::styleCaption(lengthCaption, "Duration");
        lengthCaption.setBorderSize({});
        addAndMakeVisible(lengthCaption);
        length.setSpec({"blend.length", "Duration", "", "", .05, 3600, 1, .01, 2, "s"});
        length.setName("Blend duration");
        length.setTooltip("How long it takes, about its middle. Both clips' ends move");
        const auto lasting = [this](double value) {
            const auto result = processor.document.setBlendLength(clip, value);
            if (result.failed() && onError) { onError(result.getErrorMessage()); }
            refresh();
        };
        length.onChange = lasting;
        length.onCommit = lasting;
        hold(length);
        addAndMakeVisible(length);
        pieces.setSpec({"blend.pieces", "Pieces", "", "", 1, motion::ClipBlend::mostPieces, static_cast<double>(motion::ClipBlend {}.pieces), 1, 0, ""});
        pieces.setName("Pieces");
        pieces.setTooltip("How many pieces the lines break into on the way. 1 bends each line whole");
        const auto set = [this](double value) {
            auto blend = current();
            blend.pieces = juce::roundToInt(value);
            apply(blend);
        };
        pieces.onChange = set;
        pieces.onCommit = set;
        hold(pieces);
        addChildComponent(pieces);
    }

    std::function<void(const juce::String&)> onError;

    // The second clip of the blend shown; 0 for none.
    void setClip(motion::Id value) {
        clip = value;
        refresh();
    }
    int preferredHeight() const {
        return clip == 0 ? 0 : kinds.heightFor(std::max(getWidth(), 240)) + motion::style::padding + motion::style::inspector::row * (current().kind == motion::BlendKind::morph ? 2 : 1);
    }
    void refresh() {
        if (clip == 0) { return; }
        const auto blend = current();
        const auto* track = motion::findClipTrack(processor.document.project(), clip);
        const auto locked = track == nullptr || track->locked;
        for (std::size_t index = 0; index < 3; ++index) { kinds.setState(index, index == static_cast<std::size_t>(blend.kind)); }
        kinds.setLocked(locked);
        pieces.setValue(blend.pieces);
        pieces.setEnabled(!locked);
        length.setEnabled(!locked);
        if (track != nullptr) {
            for (const auto& overlap : track->overlaps(processor.document.project().tempo())) {
                if (overlap.to == clip) { length.setValue(overlap.end - overlap.start); }
            }
        }
        const auto morphs = blend.kind == motion::BlendKind::morph;
        piecesCaption.setVisible(morphs);
        pieces.setVisible(morphs);
        resized();
    }
    void resized() override {
        auto area = getLocalBounds();
        kinds.setBounds(area.removeFromTop(kinds.heightFor(area.getWidth())));
        area.removeFromTop(motion::style::padding);
        const motion::style::PropertyGrid grid(getWidth());
        const auto lay = [&](juce::Label& caption, motion::ui::ScrubField& field) {
            const auto row = area.removeFromTop(motion::style::inspector::row).reduced(0, 3);
            field.setBounds(row.withX(grid.value).withWidth(grid.column));
            caption.setBounds(row.withRight(grid.value));
        };
        lay(lengthCaption, length);
        lay(piecesCaption, pieces);
    }

private:
    // A drag is one undo step, and Escape takes it back.
    void hold(motion::ui::ScrubField& field) {
        field.onBegin = [this] { processor.document.beginHeld({}); };
        field.onEnd = [this] { processor.document.endHeld(); };
        field.onCancel = [this] {
            processor.document.cancelHeld();
            refresh();
        };
    }
    motion::ClipBlend current() const {
        const auto* found = motion::findClip(processor.document.project(), clip);
        return found != nullptr ? found->blend : motion::ClipBlend {};
    }
    void apply(motion::ClipBlend blend) {
        const auto result = processor.document.setClipBlend(clip, blend);
        if (result.failed() && onError) { onError(result.getErrorMessage()); }
    }

    MotionProcessor& processor;
    motion::Id clip = 0;
    motion::ui::TileGrid kinds {"Blend", {
        {"Morph", "Its lines move to become the next clip's", motion::ui::pictures::blendPicture(motion::BlendKind::morph)},
        {"Fade", "One dims as the other brightens", motion::ui::pictures::blendPicture(motion::BlendKind::fade)},
        {"Draw", "One is rubbed out as the other is drawn", motion::ui::pictures::blendPicture(motion::BlendKind::draw)},
    }, 3, motion::ui::TileGrid::Look::pictures, true};
    juce::Label piecesCaption, lengthCaption;
    motion::ui::ScrubField pieces, length;
};
