#pragma once

#include "../MotionProcessor.h"
#include "MotionStyle.h"
#include "ScrubField.h"
#include "TileGrid.h"
#include <functional>

namespace motion::ui::pictures {
inline constexpr int blendSteps = 100;
inline juce::Point<float> blendRing(int step) {
    const auto turn = juce::MathConstants<float>::twoPi * static_cast<float>(step) / blendSteps;
    return juce::Point<float>(std::sin(turn), -std::cos(turn)) * .92f;
}
inline juce::Point<float> blendStar(int step) {
    const auto along = static_cast<float>(step) / 10.0f;
    const auto corner = static_cast<int>(along);
    const auto at = [](int index) {
        const auto angle = juce::MathConstants<float>::pi * static_cast<float>(index) / 5;
        return juce::Point<float>(std::sin(angle), -std::cos(angle)) * (index % 2 == 0 ? 1.0f : .42f);
    };
    return at(corner) + (at(corner + 1) - at(corner)) * (along - static_cast<float>(corner));
}
template <typename Point>
void traceBlend(juce::Path& path, int from, int to, Point&& point) {
    for (int step = from; step <= to; ++step) {
        if (step == from) { path.startNewSubPath(point(step)); } else { path.lineTo(point(step)); }
    }
}

// How one clip becomes the next, as a ring and a star: part way between
// them, one over the other, or one rubbed out as the other is drawn.
inline Picture blendPicture(BlendKind kind) {
    constexpr int steps = blendSteps;
    Picture picture;
    if (kind == BlendKind::morph) {
        traceBlend(picture.context, 0, steps, blendRing);
        traceBlend(picture.lines, 0, steps, [](int step) { return blendRing(step) + (blendStar(step) - blendRing(step)) * .62f; });
    } else if (kind == BlendKind::fade) {
        traceBlend(picture.context, 0, steps, blendRing);
        traceBlend(picture.lines, 0, steps, blendStar);
    } else {
        traceBlend(picture.lines, steps * 6 / 10, steps, blendRing);
        traceBlend(picture.lines, 0, steps * 6 / 10, blendStar);
    }
    return picture;
}
// How a clip comes out of nothing, as a star: still small, still dim, or part
// drawn.
inline Picture fadePicture(BlendKind kind) {
    constexpr int steps = blendSteps;
    Picture picture;
    if (kind != BlendKind::draw) { traceBlend(picture.context, 0, steps, blendStar); }
    if (kind == BlendKind::morph) { traceBlend(picture.lines, 0, steps, [](int step) { return blendStar(step) * .45f; }); }
    if (kind == BlendKind::draw) { traceBlend(picture.lines, 0, steps * 6 / 10, blendStar); }
    return picture;
}
}

// Properties for a blend selected on the timeline: how the first clip becomes
// the second, and for a morph how finely it breaks up. When it happens, and
// for how long, is the clips' overlap, set by dragging its edges. Or for one
// end of a clip, how it comes out of nothing or goes to it.
class MotionBlendPanel final : public juce::Component {
public:
    explicit MotionBlendPanel(MotionProcessor& owner) : processor(owner) {
        setName("Blend settings");
        addAndMakeVisible(kinds);
        kinds.setCompact(62, 0, 0);
        addChildComponent(ends);
        ends.setCompact(62, 0, 0);
        const auto choose = [this](std::size_t index) {
            auto blend = current();
            blend.kind = static_cast<motion::BlendKind>(index);
            apply(blend);
        };
        kinds.onClick = choose;
        ends.onClick = choose;
        motion::style::inspector::styleCaption(piecesCaption, "Pieces");
        piecesCaption.setBorderSize({});
        addChildComponent(piecesCaption);
        motion::style::inspector::styleCaption(lengthCaption, "Duration");
        lengthCaption.setBorderSize({});
        addAndMakeVisible(lengthCaption);
        length.setSpec({"blend.length", "Duration", "", "", .05, 3600, 1, .01, 2, "s"});
        length.setName("Blend duration");
        const auto lasting = [this](double value) {
            const auto result = end.has_value() ? processor.document.setClipFade(clip, *end, value, current()) : processor.document.setBlendLength(clip, value);
            refresh();
            return result;
        };
        length.onChange = [this, lasting](double value) {
            const auto result = lasting(value);
            if (result.failed() && onError) { onError(result.getErrorMessage()); }
        };
        length.onCommit = [this, lasting](double value) {
            const auto result = lasting(value);
            // The clips may leave it less room than the field would take.
            if (result.failed()) {
                if (!length.explain(motion::ui::Remark::failed(result).words) && onError) { onError(result.getErrorMessage()); }
            } else if (length.getValue() < value - .005) {
                length.explain(length.text() + " is the most");
            }
        };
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
        end.reset();
        refresh();
    }
    // Its start (`in`) or its end, as it comes out of nothing or goes to it.
    void setEnd(motion::Id value, bool in) {
        clip = value;
        end = in;
        refresh();
    }
    int preferredHeight() const {
        return clip == 0 ? 0 : (sound() ? 0 : kinds.heightFor(std::max(getWidth(), 240)) + motion::style::padding) + motion::style::inspector::row * (morphs() ? 2 : 1);
    }
    void refresh() {
        if (clip == 0) { return; }
        const auto blend = current();
        const auto* track = motion::findClipTrack(processor.document.project(), clip);
        const auto locked = track == nullptr || track->locked;
        for (auto* tiles : {&kinds, &ends}) {
            for (std::size_t index = 0; index < 3; ++index) { tiles->setState(index, index == static_cast<std::size_t>(blend.kind)); }
            tiles->setLocked(locked);
        }
        kinds.setVisible(!sound() && !end.has_value());
        ends.setVisible(!sound() && end.has_value());
        length.setTooltip(end.has_value() ? "How long it takes" : "How long it takes, about its middle. Both clips' ends move");
        pieces.setValue(blend.pieces);
        pieces.setEnabled(!locked);
        length.setEnabled(!locked);
        if (track != nullptr && end.has_value()) {
            for (const auto& fade : track->fades(processor.document.project().tempo())) {
                if (fade.clip == clip && fade.in == *end) { length.setValue(fade.end - fade.start); }
            }
        } else if (track != nullptr) {
            for (const auto& overlap : track->overlaps(processor.document.project().tempo())) {
                if (overlap.to == clip) { length.setValue(overlap.end - overlap.start); }
            }
        }
        piecesCaption.setVisible(morphs());
        pieces.setVisible(morphs());
        resized();
    }
    void resized() override {
        auto area = getLocalBounds();
        if (!sound()) {
            const auto tiles = area.removeFromTop(kinds.heightFor(area.getWidth()));
            kinds.setBounds(tiles);
            ends.setBounds(tiles);
            area.removeFromTop(motion::style::padding);
        }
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
        field.onEnd = [this] {
            processor.document.endHeld();
            refresh();
        };
        field.onCancel = [this] {
            processor.document.cancelHeld();
            refresh();
        };
    }
    motion::ClipBlend current() const {
        const auto* found = motion::findClip(processor.document.project(), clip);
        if (found == nullptr) { return {}; }
        return end.has_value() ? (*end ? found->fadeIn : found->fadeOut).how : found->blend;
    }
    // Sound only fades.
    bool sound() const {
        const auto* track = motion::findClipTrack(processor.document.project(), clip);
        return track != nullptr && track->kind == motion::TrackKind::audio;
    }
    bool morphs() const { return !sound() && current().kind == motion::BlendKind::morph; }
    void apply(motion::ClipBlend blend) {
        const auto result = end.has_value() ? processor.document.setClipFade(clip, *end, length.getValue(), blend) : processor.document.setClipBlend(clip, blend);
        if (result.failed() && onError) { onError(result.getErrorMessage()); }
    }

    MotionProcessor& processor;
    motion::Id clip = 0;
    std::optional<bool> end;
    motion::ui::TileGrid ends {"Comes and goes", {
        {"Morph", "It opens out of a dot, or closes to one", motion::ui::pictures::fadePicture(motion::BlendKind::morph)},
        {"Fade", "It brightens, or dims", motion::ui::pictures::fadePicture(motion::BlendKind::fade)},
        {"Draw", "It's drawn, or rubbed out", motion::ui::pictures::fadePicture(motion::BlendKind::draw)},
    }, 3, motion::ui::TileGrid::Look::pictures, true};
    motion::ui::TileGrid kinds {"Blend", {
        {"Morph", "Its lines move to become the next clip's", motion::ui::pictures::blendPicture(motion::BlendKind::morph)},
        {"Fade", "One dims as the other brightens", motion::ui::pictures::blendPicture(motion::BlendKind::fade)},
        {"Draw", "One is rubbed out as the other is drawn", motion::ui::pictures::blendPicture(motion::BlendKind::draw)},
    }, 3, motion::ui::TileGrid::Look::pictures, true};
    juce::Label piecesCaption, lengthCaption;
    motion::ui::ScrubField pieces, length;
};
