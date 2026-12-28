#pragma once

#include <JuceHeader.h>
#include "../model/LightPresets.h"
#include "../model/MirrorPresets.h"
#include "../model/ParticleChoice.h"
#include "../model/Timeline.h"
#include "../render/HiddenLineHatching.h"
#include "../render/SurfaceLines.h"
#include "GeneratorIcons.h"
#include "MotionStyle.h"

// Pictures of how a surface can draw itself, of a light's presets and of
// mirrors, for tiles and menus to choose them by. A surface's are a ball drawn that way by the same
// geometry the Scope's lines come from, seen from a little above and to the
// side. Each is in a square from -1 to 1 (y down), so they share one scale.
namespace motion::ui::pictures {
// What a surface tile shows: its lines, and faintly the ball they are on.
struct Picture {
    juce::Path lines, context;
    bool filled = false; // a chip's: an icon, rather than lines
};

enum class SurfaceLook { edges, outline, spiral, noise, slices, rings };

namespace detail {
struct Ball {
    std::vector<Vec3> corners;
    std::vector<hidden::surface::Face> faces;
    hidden::surface::Normals normals;
    int segments = 24, rings = 12;
};
// A ball of radius 1, already turned to be seen from +z.
inline const Ball& ball() {
    static const Ball made = [] {
        Ball result;
        const auto pi = juce::MathConstants<double>::pi;
        for (int ring = 0; ring <= result.rings; ++ring) {
            for (int segment = 0; segment < result.segments; ++segment) {
                const auto latitude = pi * ring / result.rings - pi / 2, longitude = 2 * pi * segment / result.segments;
                result.corners.push_back(Vec3 {std::cos(latitude) * std::cos(longitude), std::sin(latitude), std::cos(latitude) * std::sin(longitude)});
            }
        }
        for (std::uint32_t ring = 0; ring < static_cast<std::uint32_t>(result.rings); ++ring) {
            for (std::uint32_t segment = 0; segment < static_cast<std::uint32_t>(result.segments); ++segment) {
                const auto segments = static_cast<std::uint32_t>(result.segments);
                const auto a = ring * segments + segment, b = ring * segments + (segment + 1) % segments;
                result.faces.push_back({a, b + segments, b});
                result.faces.push_back({a, a + segments, b + segments});
            }
        }
        result.normals = hidden::surface::normalsOf(result.corners, result.faces);
        return result;
    }();
    return made;
}
// The view: turned a little, tipped to look down on it.
inline Vec3 turned(Vec3 point) {
    constexpr double yaw = -.45, tip = .38;
    const auto x = point.x * std::cos(yaw) + point.z * std::sin(yaw);
    const auto z = -point.x * std::sin(yaw) + point.z * std::cos(yaw);
    return {x, point.y * std::cos(tip) - z * std::sin(tip), point.y * std::sin(tip) + z * std::cos(tip)};
}
inline juce::Point<float> onTile(Vec3 point) {
    const auto seen = turned(point);
    return {static_cast<float>(seen.x), static_cast<float>(-seen.y)};
}
// Whether a point of the ball (its own normal) faces the eye.
inline bool facing(Vec3 point) { return turned(point).z > 0; }

// A line over the ball, `at(share)` along it, where it faces the eye: in
// `steps`, and to exactly where it turns away, so it meets the rim.
template <typename At>
void traceFacing(juce::Path& path, At&& at, int steps) {
    const auto rim = [&](double nearby, double farthest) {
        for (int halving = 0; halving < 30; ++halving) {
            const auto middle = (nearby + farthest) * .5;
            (facing(at(middle)) ? nearby : farthest) = middle;
        }
        return at(nearby);
    };
    bool open = false;
    double previous = 0;
    for (int step = 0; step <= steps; ++step) {
        const auto share = static_cast<double>(step) / steps;
        const auto point = at(share);
        if (!facing(point)) {
            if (open) { path.lineTo(onTile(rim(previous, share))); }
            open = false;
        } else if (open) {
            path.lineTo(onTile(point));
        } else {
            path.startNewSubPath(onTile(step == 0 ? point : rim(share, previous)));
            if (step > 0) { path.lineTo(onTile(point)); }
            open = true;
        }
        previous = share;
    }
}

// Pieces laid on the ball, where they face the eye, following its curve.
inline juce::Path laid(const std::vector<hidden::surface::Piece>& pieces) {
    const auto& made = ball();
    juce::Path path;
    for (const auto& piece : pieces) {
        traceFacing(path, [&](double share) {
            return hidden::surface::smoothAt(made.corners, made.faces, made.normals, piece.face, hidden::mixed(piece.from, piece.to, share));
        }, 3);
    }
    return path;
}

inline juce::Path circle() {
    juce::Path path;
    path.addEllipse(-1, -1, 2, 2);
    return path;
}

// The ball's parallels and meridians, its near side.
inline juce::Path edges() {
    const auto pi = juce::MathConstants<double>::pi;
    juce::Path path;
    const auto trace = [&](auto&& at) { traceFacing(path, at, 96); };
    constexpr int rings = 6, segments = 10;
    for (int ring = 1; ring < rings; ++ring) {
        const auto latitude = pi * ring / rings - pi / 2;
        trace([&](double share) { return Vec3 {std::cos(latitude) * std::cos(2 * pi * share), std::sin(latitude), std::cos(latitude) * std::sin(2 * pi * share)}; });
    }
    for (int segment = 0; segment < segments; ++segment) {
        const auto longitude = 2 * pi * segment / segments;
        trace([&](double share) {
            const auto latitude = pi * share - pi / 2;
            return Vec3 {std::cos(latitude) * std::cos(longitude), std::sin(latitude), std::cos(latitude) * std::sin(longitude)};
        });
    }
    return path;
}

}

inline const Picture& surfacePicture(SurfaceLook look) {
    static const auto made = [] {
        using hidden::surface::Pattern;
        const auto& ball = detail::ball();
        const auto pattern = [&](Pattern kind, double across) { return detail::laid(hidden::surface::pattern(ball.corners, ball.faces, kind, across, .15)); };
        std::array<Picture, 6> result;
        const auto outline = detail::circle();
        auto edges = detail::edges();
        edges.addPath(outline);
        result[static_cast<std::size_t>(SurfaceLook::edges)] = {edges, {}};
        result[static_cast<std::size_t>(SurfaceLook::outline)] = {outline, {}};
        result[static_cast<std::size_t>(SurfaceLook::spiral)] = {pattern(Pattern::spiral, 5), outline};
        result[static_cast<std::size_t>(SurfaceLook::noise)] = {pattern(Pattern::noise, 6), outline};
        result[static_cast<std::size_t>(SurfaceLook::slices)] = {pattern(Pattern::slices, 7), outline};
        result[static_cast<std::size_t>(SurfaceLook::rings)] = {pattern(Pattern::rings, 6), outline};
        return result;
    }();
    return made[static_cast<std::size_t>(look)];
}

// How a camera shades what light falls on: by brightness (a ball's lines
// bright where it is lit and faint where not), or by hatching (a Hilbert
// curve over the frame, dense where it falls on light).
enum class Shading { brightness, hatching };
inline const Picture& shadingPicture(Shading shading) {
    static const auto made = [] {
        std::array<Picture, 2> result;
        const Vec3 toward = Vec3 {-.6, .55, .58}.normalized().value();
        // The ball's lines, split by how lit they are.
        Picture bright;
        bright.lines.addEllipse(-1, -1, 2, 2);
        const auto pi = juce::MathConstants<double>::pi;
        // Each short stretch bright or faint as the light falls on its middle.
        const auto stretch = [&](Vec3 from, Vec3 to) {
            if (!detail::facing(from) || !detail::facing(to)) { return; }
            auto& path = ((from + to) * .5).dot(toward) > .15 ? bright.lines : bright.context;
            path.startNewSubPath(detail::onTile(from));
            path.lineTo(detail::onTile(to));
        };
        const auto on = [&](double latitude, double longitude) { return Vec3 {std::cos(latitude) * std::cos(longitude), std::sin(latitude), std::cos(latitude) * std::sin(longitude)}; };
        // Few lines: it is drawn as small as a chip's icon.
        for (int ring = 1; ring < 4; ++ring) {
            const auto latitude = pi * ring / 4 - pi / 2;
            for (int step = 0; step < 64; ++step) { stretch(on(latitude, 2 * pi * step / 64), on(latitude, 2 * pi * (step + 1) / 64)); }
        }
        for (int meridian = 0; meridian < 6; ++meridian) {
            const auto longitude = 2 * pi * meridian / 6;
            for (int step = 0; step < 32; ++step) { stretch(on(pi * step / 32 - pi / 2, longitude), on(pi * (step + 1) / 32 - pi / 2, longitude)); }
        }
        result[static_cast<std::size_t>(Shading::brightness)] = bright;
        // A disc lit from the upper left, hatched by the curve itself.
        Picture hatched;
        hatched.lines.addEllipse(-1, -1, 2, 2);
        const auto look = [&](double x, double y) -> std::optional<hidden::hatching::Seen> {
            const auto r = x * x + y * y;
            if (r > .97) { return std::nullopt; }
            // On the tile y runs down.
            const Vec3 normal {x, y, std::sqrt(1 - r)};
            return hidden::hatching::Seen {0, {x, -y, 0}, std::max(0.0, normal.dot(toward))};
        };
        bool open = false;
        for (const auto& stroke : hidden::hatching::strokes(1, 12, look)) {
            open = false;
            for (const auto& point : stroke.points) {
                const juce::Point<float> at(static_cast<float>(point.at.x), static_cast<float>(point.at.y));
                if (open) { hatched.lines.lineTo(at); } else { hatched.lines.startNewSubPath(at); }
                open = true;
            }
        }
        result[static_cast<std::size_t>(Shading::hatching)] = hatched;
        return result;
    }();
    return made[static_cast<std::size_t>(shading)];
}

// A preset's name short enough for a small tile.
inline juce::String lightPresetShortName(LightPreset preset) {
    return preset == LightPreset::flickeringBulb ? juce::String("Flicker") : juce::String(lightPresetName(preset).data());
}

// A light's preset, or none: a glyph of how it moves on its own.
inline juce::Path lightPresetPicture(std::optional<LightPreset> preset) {
    juce::Path path;
    // A steady light is a point light as it is: its glyph.
    if (!preset.has_value()) { return lightGlyph(GeneratorKind::pointLight); }
    switch (*preset) {
        case LightPreset::fire:
            // Two tongues of flame.
            path.startNewSubPath(0, .85f);
            path.cubicTo(-.62f, .85f, -.72f, .25f, -.38f, -.12f);
            path.cubicTo(-.3f, .12f, -.18f, .2f, -.08f, .16f);
            path.cubicTo(-.28f, -.3f, .02f, -.62f, .12f, -.88f);
            path.cubicTo(.3f, -.5f, .72f, -.2f, .62f, .32f);
            path.cubicTo(.56f, .68f, .3f, .85f, 0, .85f);
            path.closeSubPath();
            path.startNewSubPath(0, .85f);
            path.cubicTo(-.24f, .85f, -.3f, .55f, -.12f, .3f);
            path.cubicTo(-.02f, .42f, .08f, .4f, .1f, .26f);
            path.cubicTo(.26f, .44f, .3f, .82f, 0, .85f);
            break;
        case LightPreset::candle:
            path.addRoundedRectangle(-.24f, -.02f, .48f, .9f, .05f);
            path.startNewSubPath(0, -.12f);
            path.cubicTo(-.2f, -.22f, -.16f, -.5f, 0, -.82f);
            path.cubicTo(.16f, -.5f, .2f, -.22f, 0, -.12f);
            path.closeSubPath();
            break;
        case LightPreset::flickeringBulb:
            path.startNewSubPath(-.2f, .42f);
            path.cubicTo(-.2f, .22f, -.48f, .1f, -.48f, -.22f);
            path.cubicTo(-.48f, -.56f, -.24f, -.76f, 0, -.76f);
            path.cubicTo(.24f, -.76f, .48f, -.56f, .48f, -.22f);
            path.cubicTo(.48f, .1f, .2f, .22f, .2f, .42f);
            path.closeSubPath();
            path.startNewSubPath(-.16f, .58f);
            path.lineTo(.16f, .58f);
            path.startNewSubPath(-.1f, .74f);
            path.lineTo(.1f, .74f);
            // Its flicker: a broken zigzag either side.
            for (const auto side : {-1.0f, 1.0f}) {
                path.startNewSubPath(side * .62f, -.6f);
                path.lineTo(side * .78f, -.38f);
                path.lineTo(side * .64f, -.24f);
                path.lineTo(side * .82f, 0);
            }
            break;
        case LightPreset::pulse:
            // Swelling and fading twice, about the middle.
            path.startNewSubPath(-.9f, .34f);
            for (int step = 1; step <= 48; ++step) {
                const auto x = -.9f + 1.8f * static_cast<float>(step) / 48;
                path.lineTo(x, .34f - .68f * std::pow(std::sin((x + .9f) / 1.8f * juce::MathConstants<float>::pi * 2), 2.0f));
            }
            break;
        case LightPreset::strobe:
            // Short flashes, far apart.
            path.startNewSubPath(-.9f, .4f);
            for (const auto x : {-.55f, -.05f, .45f}) {
                path.lineTo(x, .4f);
                path.lineTo(x, -.4f);
                path.lineTo(x + .1f, -.4f);
                path.lineTo(x + .1f, .4f);
            }
            path.lineTo(.9f, .4f);
            break;
    }
    return path;
}

// A box drawn as a wireframe (every edge, seen through it) or solid (its
// far edges hidden by its faces), for choosing whether a surface hides what
// is behind it.
inline Picture solidityPicture(bool solid) {
    // Its front, and its back up and to the right.
    const std::array<juce::Point<float>, 4> front {{{-.85f, -.3f}, {.35f, -.3f}, {.35f, .9f}, {-.85f, .9f}}};
    const juce::Point<float> back {.5f, -.6f};
    Picture picture;
    const auto edge = [&](juce::Point<float> from, juce::Point<float> to) {
        picture.lines.startNewSubPath(from);
        picture.lines.lineTo(to);
    };
    for (std::size_t corner = 0; corner < 4; ++corner) { edge(front[corner], front[(corner + 1) % 4]); }
    // The back's top and right edges, and the three edges joining them to
    // the front, show either way; its bottom-left corner's three only when
    // seen through.
    edge(front[0] + back, front[1] + back);
    edge(front[1] + back, front[2] + back);
    for (std::size_t corner = 0; corner < 3; ++corner) { edge(front[corner], front[corner] + back); }
    if (!solid) {
        edge(front[2] + back, front[3] + back);
        edge(front[3] + back, front[0] + back);
        edge(front[3], front[3] + back);
    }
    return picture;
}

// A mirror ball, small: round, a horizon across it and a glint.
inline Picture mirrorBall() {
    juce::Path path;
    path.addEllipse(-.9f, -.9f, 1.8f, 1.8f);
    path.startNewSubPath(-.88f, .12f);
    path.quadraticTo(0, .5f, .88f, .12f);
    path.startNewSubPath(-.42f, -.5f);
    path.quadraticTo(-.5f, -.2f, -.3f, -.06f);
    return {path, {}};
}
// A flat mirror: a pane turned to show its face, glints across it.
inline Picture flatMirror() {
    juce::Path pane;
    pane.startNewSubPath(-.72f, -.62f);
    pane.lineTo(.5f, -.86f);
    pane.lineTo(.72f, .62f);
    pane.lineTo(-.5f, .86f);
    pane.closeSubPath();
    juce::Path glints;
    glints.startNewSubPath(-.36f, .08f);
    glints.lineTo(.02f, -.42f);
    glints.startNewSubPath(-.18f, .36f);
    glints.lineTo(.34f, -.32f);
    pane.addPath(glints);
    return {pane, {}};
}
// A mirror preset's picture: a ball for a round one, else a pane.
inline Picture ofMirror(const MirrorPreset& preset) { return preset.generator == "sphere" ? mirrorBall() : flatMirror(); }

// How one line of lyrics gives way to the next, as two letters: both there,
// one typed, one half drawn, one on its way to being the other, one faint.
inline Picture linePicture(LineChange change) {
    juce::GlyphArrangement glyphs;
    glyphs.addLineOfText(motion::style::body(), "ab", 0, 0);
    juce::Path a, b;
    glyphs.getGlyph(0).createPath(a);
    glyphs.getGlyph(1).createPath(b);
    // As wide as the square, a letter each side of the middle.
    const auto whole = a.getBounds().getUnion(b.getBounds());
    const auto size = 1.7f / std::max(whole.getWidth(), whole.getHeight());
    const auto fit = juce::AffineTransform::translation(-whole.getCentreX(), -whole.getCentreY()).scaled(size);
    a.applyTransform(fit);
    b.applyTransform(fit);
    Picture picture;
    if (change == LineChange::cut) {
        picture.lines = a;
        picture.lines.addPath(b);
    } else if (change == LineChange::type) {
        picture.lines = a;
        const auto x = (a.getBounds().getRight() + b.getBounds().getX()) / 2;
        picture.lines.startNewSubPath(x, -1);
        picture.lines.lineTo(x, 1);
        picture.context = b;
    } else if (change == LineChange::draw) {
        picture.lines = a;
        const auto length = b.getLength();
        for (int step = 0; step <= 24; ++step) {
            const auto point = b.getPointAlongPath(length * .42f * static_cast<float>(step) / 24);
            if (step == 0) { picture.lines.startNewSubPath(point); } else { picture.lines.lineTo(point); }
        }
        picture.context = b;
    } else if (change == LineChange::morph) {
        // Part way from one letter to the other, in the middle.
        constexpr int steps = 72;
        const auto first = a.getBounds().getCentre(), second = b.getBounds().getCentre();
        const auto outer = [](const juce::Path& letter) {
            juce::Path longest, part;
            for (juce::PathFlatteningIterator point(letter, {}, .01f); point.next();) {
                if (point.subPathIndex > 0 && part.isEmpty() && point.x1 != point.x2) { part.startNewSubPath(point.x1, point.y1); }
                if (part.isEmpty()) { part.startNewSubPath(point.x1, point.y1); }
                part.lineTo(point.x2, point.y2);
                if (point.isLastInSubpath() || point.closesSubPath) {
                    if (part.getLength() > longest.getLength()) { longest = part; }
                    part.clear();
                }
            }
            return longest;
        };
        const auto from = outer(a), to = outer(b);
        for (int step = 0; step <= steps; ++step) {
            const auto along = static_cast<float>(step) / steps;
            const auto start = from.getPointAlongPath(from.getLength() * along) - first, end = to.getPointAlongPath(to.getLength() * along) - second;
            const auto point = (start + (end - start) * .5f) * 1.25f;
            if (step == 0) { picture.lines.startNewSubPath(point); } else { picture.lines.lineTo(point); }
        }
        picture.context = b;
        picture.context.applyTransform(juce::AffineTransform::translation(-second.x, -second.y).scaled(1.25f));
    } else {
        picture.context = a;
        picture.lines = b;
    }
    return picture;
}

// How particles come out.
inline Picture particlePicture(particles::Way way) {
    juce::Path path;
    const auto stroke = [&path](float ax, float ay, float bx, float by) {
        path.startNewSubPath(ax, ay);
        path.lineTo(bx, by);
    };
    if (way == particles::Way::burst) {
        for (int spoke = 0; spoke < 10; ++spoke) {
            const auto angle = juce::MathConstants<float>::twoPi * static_cast<float>(spoke) / 10;
            stroke(.36f * std::sin(angle), -.36f * std::cos(angle), .92f * std::sin(angle), -.92f * std::cos(angle));
        }
    } else if (way == particles::Way::jet) {
        stroke(0, .95f, 0, -.35f);
        stroke(0, .95f, -.42f, -.35f);
        stroke(0, .95f, .42f, -.35f);
        for (const auto side : {-1.0f, 1.0f}) {
            path.startNewSubPath(.47f * side, -.55f);
            path.quadraticTo(.68f * side, -.95f, .95f * side, -.2f);
        }
        stroke(0, -.6f, 0, -.85f);
    } else if (way == particles::Way::fall) {
        for (int dash = 0; dash < 5; ++dash) { stroke(-.95f + .42f * static_cast<float>(dash), -.9f, -.73f + .42f * static_cast<float>(dash), -.9f); }
        for (const auto& [x, y] : std::array<std::array<float, 2>, 8> {{{-.75f, -.5f}, {-.1f, -.3f}, {.5f, -.55f}, {.85f, -.05f}, {-.5f, .2f}, {.2f, .4f}, {-.85f, .7f}, {.65f, .65f}}}) { stroke(x, y, x, y + .24f); }
    } else {
        for (const auto& [x, y] : std::array<std::array<float, 2>, 11> {{{-.85f, -.5f}, {-.25f, -.8f}, {.4f, -.45f}, {.9f, -.75f}, {-.6f, .05f}, {.05f, -.1f}, {.7f, .15f}, {-.9f, .65f}, {-.3f, .6f}, {.35f, .6f}, {.9f, .75f}}}) { path.addEllipse(x - .045f, y - .045f, .09f, .09f); }
    }
    return {path, {}};
}
}
