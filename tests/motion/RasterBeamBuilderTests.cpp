#include "../../Source/motion/import/RasterBeamBuilder.h"
#include <cstdlib>
#include <iostream>
#include <cstring>
#include <set>

namespace {
void check(bool condition, const char* message) {
    if (!condition) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
bool dark(const motion::PointSample& p) { return p.r == 0 && p.g == 0 && p.b == 0; }
bool nearby(float a, float b) { return std::abs(a - b) < 1.0e-6f; }
struct Image {
    int width, height;
    std::vector<std::uint8_t> pixels;
    Image(int w, int h) : width(w), height(h), pixels(static_cast<std::size_t>(w) * h * 4) {}
    void set(int x, int y, std::array<std::uint8_t, 4> rgba = {255, 255, 255, 255}) {
        std::copy(rgba.begin(), rgba.end(), pixels.begin() + (static_cast<std::size_t>(y) * width + x) * 4);
    }
    motion::RasterBeamBuilder::Result build(const motion::RasterSettings& settings, const std::atomic<bool>* cancel = nullptr) const {
        return motion::RasterBeamBuilder::build(pixels.data(), pixels.size(), width, height, settings, cancel);
    }
};
void verify(const motion::RasterBeamBuilder::Result& result, std::size_t size) {
    check(static_cast<bool>(result), result.error.c_str());
    check(result.points.size() == size, "exact output size");
    check(dark(result.points.front()) && dark(result.points.back()), "cyclic seam is fully dark");
    for (std::size_t i = 0; i < size; ++i) {
        const auto& p = result.points[i];
        const auto& q = result.points[(i + 1) % size];
        check(std::isfinite(p.x) && std::isfinite(p.y) && p.x >= -1 && p.x <= 1 && p.y >= -1 && p.y <= 1, "finite normalized geometry");
        check(p.r >= 0 && p.r <= 1 && p.g >= 0 && p.g <= 1 && p.b >= 0 && p.b <= 1, "finite source colour");
        // An on/off transition must be a stationary fade; only pairs of dark
        // samples may travel between separate illuminated paths.
        if (dark(p) != dark(q)) { check(nearby(p.x, q.x) && nearby(p.y, q.y), "blanking preserves XY and prevents bright travel"); }
    }
}
std::size_t pathCount(const motion::RasterBeamBuilder::Result& result) {
    std::size_t count = 0;
    for (std::size_t i = 1; i < result.points.size(); ++i) {
        if (dark(result.points[i - 1]) && !dark(result.points[i])) { ++count; }
    }
    return count;
}
}
int main() {
    using Builder = motion::RasterBeamBuilder;
    motion::RasterSettings settings;
    settings.smooth = false;
    settings.threshold = 0.1;
    settings.pointsPerFrame = 64;
    Image rectangle(8, 4);
    for (int y = 1; y < 3; ++y) { for (int x = 2; x < 6; ++x) { rectangle.set(x, y, {255, 64, 32, 255}); } }
    auto outline = rectangle.build(settings);
    verify(outline, 64);
    check(pathCount(outline) == 1, "rectangle is one closed path");
    float maxX = 0, maxY = 0;
    for (const auto& p : outline.points) {
        maxX = std::max(maxX, std::abs(p.x)); maxY = std::max(maxY, std::abs(p.y));
        if (!dark(p)) { check(nearby(p.r, 1) && nearby(p.g, 64.0f / 255) && nearby(p.b, 32.0f / 255), "contour samples source RGB"); }
    }
    check(nearby(maxX, .5f) && nearby(maxY, .25f), "aspect preserved and centered");
    check(outline.points[1].y > 0, "image top maps to positive Y");
    auto repeated = rectangle.build(settings);
    check(std::memcmp(outline.points.data(), repeated.points.data(), 64 * sizeof(motion::PointSample)) == 0, "deterministic exact samples");

    Image ring(5, 5);
    for (int y = 0; y < 5; ++y) { for (int x = 0; x < 5; ++x) { if (x == 0 || y == 0 || x == 4 || y == 4) { ring.set(x, y); } } }
    auto rings = ring.build(settings);
    verify(rings, 64);
    check(pathCount(rings) == 2, "ring includes outer and hole contours");
    Image islands(5, 2);
    islands.set(0, 0); islands.set(4, 1);
    auto separate = islands.build(settings);
    verify(separate, 64);
    check(pathCount(separate) == 2, "disconnected islands stay separate");
    Image diagonal(2, 2);
    diagonal.set(0, 0); diagonal.set(1, 1);
    auto diagonalResult = diagonal.build(settings);
    verify(diagonalResult, 64);
    check(pathCount(diagonalResult) == 2, "diagonal contact does not join contours");

    Image alpha(2, 1);
    alpha.set(0, 0, {255, 255, 255, 0}); alpha.set(1, 0, {255, 255, 255, 128});
    auto alphaResult = alpha.build(settings);
    verify(alphaResult, 64);
    check(pathCount(alphaResult) == 1, "transparent pixel excluded");
    for (const auto& p : alphaResult.points) { if (!dark(p)) { check(nearby(p.r, 128.0f / 255), "alpha multiplies emitted RGB"); } }
    settings.threshold = .75;
    auto thresholded = alpha.build(settings);
    verify(thresholded, 64);
    check(pathCount(thresholded) == 0, "threshold uses alpha weighted luminance");
    settings.threshold = .1;
    Image black(2, 1);
    black.set(0, 0, {0, 0, 0, 255}); black.set(1, 0, {0, 0, 0, 0});
    settings.invert = true;
    auto inverted = black.build(settings);
    verify(inverted, 64);
    check(pathCount(inverted) == 1, "inverted black artwork emits light without reviving transparency");
    settings.invert = false;
    settings.threshold = 0;
    check(pathCount(black.build(settings)) == 0, "zero threshold does not light black");

    settings.mode = motion::RasterSettings::Mode::scanlines;
    settings.threshold = .1;
    Image scan(4, 2);
    for (int y = 0; y < 2; ++y) { for (int x = 0; x < 4; ++x) { scan.set(x, y, {static_cast<std::uint8_t>(64 + 40 * x), 180, 255, 255}); } }
    auto scanResult = scan.build(settings);
    verify(scanResult, 64);
    check(pathCount(scanResult) == 2, "scanline lit runs are separate paths");
    std::vector<float> startX;
    for (std::size_t i = 1; i < scanResult.points.size(); ++i) { if (dark(scanResult.points[i - 1]) && !dark(scanResult.points[i])) { startX.push_back(scanResult.points[i].x); } }
    check(startX[0] < 0 && startX[1] > 0, "scanline traversal is serpentine");
    check(scanResult.points[1].r < scanResult.points[20].r, "scanlines retain varying source colour");
    verify(islands.build(settings), 64);

    settings.mode = motion::RasterSettings::Mode::contours;
    settings.pointsPerFrame = 16;
    Image complex(5, 5);
    for (int y = 0; y < 5; y += 2) { for (int x = 0; x < 5; x += 2) { complex.set(x, y); } }
    // More to draw than the budget allows: the longest paths that fit are
    // kept, and the rest are left out.
    auto crowded = complex.build(settings);
    verify(crowded, 16);
    check(pathCount(crowded) > 0 && pathCount(crowded) < 9, "insufficient corner and blanking budget keeps the paths that fit");
    std::atomic<bool> cancel {true};
    check(!rectangle.build(settings, &cancel), "cancellation rejects work");
    settings.threshold = std::numeric_limits<double>::quiet_NaN();
    check(!rectangle.build(settings), "nonfinite threshold rejected");
    settings.threshold = .1;
    settings.pointsPerFrame = 15;
    check(!rectangle.build(settings), "point budget lower bound");
    settings.pointsPerFrame = 16385;
    check(!rectangle.build(settings), "point budget upper bound");
    check(!Builder::build(rectangle.pixels.data(), rectangle.pixels.size() - 1, 8, 4, {}), "truncated input rejected");
    check(!Builder::build(rectangle.pixels.data(), rectangle.pixels.size(), 513, 4, {}), "oversized dimensions rejected");

    // Exhaust all 3x3 masks: exercises holes, diagonal junctions, one-pixel
    // runs, boundary contours and closure while sanitizers check indexing.
    settings.pointsPerFrame = 128;
    for (unsigned bits = 0; bits < 512; ++bits) {
        Image tiny(3, 3);
        for (int i = 0; i < 9; ++i) { if ((bits & (1u << i)) != 0) { tiny.set(i % 3, i / 3); } }
        for (const auto mode : {motion::RasterSettings::Mode::contours, motion::RasterSettings::Mode::scanlines, motion::RasterSettings::Mode::hilbert, motion::RasterSettings::Mode::sketch}) {
            settings.mode = mode;
            verify(tiny.build(settings), 128);
        }
    }
    Image maximum(512, 512);
    for (int y = 0; y < 512; ++y) { for (int x = 0; x < 512; ++x) { maximum.set(x, y); } }
    settings.pointsPerFrame = 16384;
    settings.mode = motion::RasterSettings::Mode::contours;
    verify(maximum.build(settings), 16384);
    settings.mode = motion::RasterSettings::Mode::scanlines;
    auto maximumScan = maximum.build(settings);
    verify(maximumScan, 16384);
    check(pathCount(maximumScan) == 512, "maximum raster retains every scanline");
    // A sketch marks what is darker than its surroundings: a dark ring on a
    // light wall, the same in a bright room as in a dim one, and neither the
    // wall itself, the picture's edges nor the empty bands round it.
    {
        const auto room = [](int width, int height, int top, int bottom, double light, bool ring) {
            Image picture(width, height);
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    if (y < top || y >= bottom) { picture.set(x, y, {0, 0, 0, 0}); continue; }
                    const auto from = std::hypot(x - width * .5, y - height * .5);
                    // The wall is brighter on one side, as a room is.
                    const auto wall = light * (.8 + .4 * x / width);
                    const auto v = static_cast<std::uint8_t>(std::clamp(ring && std::abs(from - 40) < 3 ? wall * .4 : wall, 0.0, 255.0));
                    picture.set(x, y, {v, v, v, 255});
                }
            }
            return picture;
        };
        motion::RasterSettings sketch;
        sketch.mode = motion::RasterSettings::Mode::sketch;
        const auto offRing = [](const Builder::Result& result) {
            // The ring is 40 of the 256 pixels across; within a few of it.
            int astray = 0, drawn = 0;
            for (const auto& p : result.points) {
                if (dark(p)) { continue; }
                ++drawn;
                astray += std::abs(std::hypot(p.x, p.y) * 128 - 40) > 6 ? 1 : 0;
                check(p.r == 1 && p.g == 1 && p.b == 1, "a sketch is drawn in white");
            }
            check(drawn > 1000, "the ring is drawn");
            return astray;
        };
        for (const auto light : {200.0, 40.0}) {
            auto bright = room(256, 256, 0, 256, light, true);
            const auto result = bright.build(sketch);
            verify(result, sketch.pointsPerFrame);
            check(offRing(result) == 0, "a sketch draws the ring and nothing else, in any light");
            auto wide = room(256, 256, 56, 200, light, true);
            check(offRing(wide.build(sketch)) == 0, "the bands round a picture aren't sketched");
            auto wall = room(256, 256, 0, 256, light, false);
            check(pathCount(wall.build(sketch)) == 0, "a plain wall is left empty");
        }
        // A flat cut-out has nothing darker in it, but it has an edge.
        Image cutout(256, 256);
        for (int y = 0; y < 256; ++y) { for (int x = 0; x < 256; ++x) { cutout.set(x, y, std::hypot(x - 128, y - 128) < 40 ? std::array<std::uint8_t, 4> {40, 225, 255, 255} : std::array<std::uint8_t, 4> {0, 0, 0, 0}); } }
        check(offRing(cutout.build(sketch)) == 0, "a cut-out's edge is sketched");
        // A square cut-out beside a slanted one: whole, its corners in place.
        Image shapes(256, 256);
        for (int y = 0; y < 256; ++y) {
            for (int x = 0; x < 256; ++x) {
                const auto square = x >= 20 && x < 100 && y >= 60 && y < 200, slant = x >= 150 && x < 230 && y >= 60 + (x - 150) && y < 200;
                shapes.set(x, y, square || slant ? std::array<std::uint8_t, 4> {200, 200, 200, 255} : std::array<std::uint8_t, 4> {0, 0, 0, 0});
            }
        }
        const auto outlined = shapes.build(sketch);
        const auto reaches = [&](double x, double y) {
            return std::any_of(outlined.points.begin(), outlined.points.end(), [&](const auto& p) { return !dark(p) && std::hypot(p.x * 128 + 128 - x, 128 - p.y * 128 - y) < 2; });
        };
        for (const auto& [x, y] : std::vector<std::pair<double, double>> {{20, 60}, {100, 60}, {100, 200}, {20, 200}, {60, 60}, {150, 60}, {190, 100}, {215, 125}, {150, 200}, {230, 200}}) { check(reaches(x, y), "a cut-out's corners and slopes are all drawn"); }
        // Outlines smoothed: a disc's edge stays on its circle, in its own
        // colour, where the pixels' edges step off it.
        motion::RasterSettings outline;
        const auto strays = [&](bool smooth) {
            outline.smooth = smooth;
            const auto drawn = cutout.build(outline);
            verify(drawn, outline.pointsPerFrame);
            double furthest = 0;
            for (const auto& p : drawn.points) {
                if (dark(p)) { continue; }
                check(std::abs(p.r * 255 - 40) < 1 && std::abs(p.g * 255 - 225) < 1, "smoothed outlines keep the picture's colours");
                furthest = std::max<double>(furthest, std::abs(std::hypot(p.x * 128, p.y * 128) - 40));
            }
            return furthest;
        };
        check(strays(true) < strays(false) * .75, "Smooth takes the steps out of a curve");
        // A line a pixel wide, and a lone pixel, are as bright as they were.
        Image thin(64, 64);
        for (int at = 8; at < 56; ++at) { thin.set(at, 20, {200, 100, 50, 255}); thin.set(at, at, {200, 100, 50, 255}); }
        thin.set(50, 10, {200, 100, 50, 255});
        outline.smooth = true;
        const auto drawnThin = thin.build(outline);
        verify(drawnThin, outline.pointsPerFrame);
        int bright = 0, dim = 0;
        for (const auto& p : drawnThin.points) { (std::abs(p.r * 255 - 200) < 1 ? bright : dim) += 1; }
        check(bright > dim * 8, "thin lines keep their colour when smoothed");
        // More lines, more drawn.
        Image grain(128, 128);
        unsigned noise = 1;
        for (int y = 0; y < 128; ++y) { for (int x = 0; x < 128; ++x) { noise = noise * 1103515245u + 12345u; const auto v = static_cast<std::uint8_t>(90 + (noise >> 16) % 80); grain.set(x, y, {v, v, v, 255}); } }
        sketch.pointsPerFrame = 16384;
        sketch.lines = .1;
        const auto few = pathCount(grain.build(sketch));
        sketch.lines = .9;
        check(pathCount(grain.build(sketch)) > few * 2, "Lines draws more or less of the picture");
        sketch.lines = 1.5;
        check(!grain.build(sketch), "lines out of range rejected");
    }
    // Hilbert: one curve, denser where brighter, in each pixel's hue at full
    // brightness, as fine as the budget allows.
    {
        Image ramp(64, 64);
        for (int y = 0; y < 64; ++y) { for (int x = 0; x < 64; ++x) { const auto v = static_cast<std::uint8_t>(40 + 215 * x / 63); ramp.set(x, y, {v, static_cast<std::uint8_t>(v / 2), 0, 255}); } }
        motion::RasterSettings hilbert;
        hilbert.mode = motion::RasterSettings::Mode::hilbert;
        hilbert.pointsPerFrame = 2048;
        const auto result = ramp.build(hilbert);
        verify(result, 2048);
        // Distinct places the curve turns at, by side of the picture.
        std::set<std::pair<long, long>> left, right;
        int dim = 0, jumps = 0;
        for (std::size_t i = 0; i < result.points.size(); ++i) {
            const auto& p = result.points[i];
            if (dark(p)) { continue; }
            dim += std::abs(std::max({p.r, p.g, p.b}) - 1.0f) > 1.0e-4f ? 1 : 0;
            (p.x < 0 ? left : right).insert({std::lround(p.x * 1.0e4), std::lround(p.y * 1.0e4)});
            const auto& q = result.points[(i + 1) % result.points.size()];
            jumps += !dark(q) && std::hypot(q.x - p.x, q.y - p.y) > .2f ? 1 : 0;
        }
        check(right.size() > 2 * left.size(), "brighter, denser");
        check(dim == 0, "drawn at full brightness: density shows it");
        check(jumps == 0, "one line, step by step");
        check(pathCount(result) == 1, "lit throughout, one curve");
        // Too fine for the budget, it coarsens evenly rather than failing.
        hilbert.pointsPerFrame = 256;
        verify(ramp.build(hilbert), 256);
        // Below the threshold it is left out.
        Image half(32, 32);
        for (int y = 0; y < 32; ++y) { for (int x = 16; x < 32; ++x) { half.set(x, y); } }
        hilbert.pointsPerFrame = 1024;
        const auto halved = half.build(hilbert);
        verify(halved, 1024);
        int onDark = 0;
        for (const auto& p : halved.points) { onDark += !dark(p) && p.x < -.06f ? 1 : 0; }
        check(onDark == 0, "nothing over the dark half");
        // By colour, for a scope with brightness: as dense all over, the
        // beam's colour the picture's.
        hilbert.shading = motion::RasterSettings::Shading::colour;
        hilbert.pointsPerFrame = 2048;
        const auto coloured = ramp.build(hilbert);
        verify(coloured, 2048);
        std::set<std::pair<long, long>> leftCells, rightCells;
        double leftRed = 0, rightRed = 0;
        int leftCount = 0, rightCount = 0;
        for (const auto& p : coloured.points) {
            if (dark(p)) { continue; }
            (p.x < 0 ? leftCells : rightCells).insert({std::lround(p.x * 1.0e4), std::lround(p.y * 1.0e4)});
            (p.x < 0 ? leftRed : rightRed) += p.r;
            ++(p.x < 0 ? leftCount : rightCount);
        }
        const auto ratio = static_cast<double>(rightCells.size()) / static_cast<double>(std::max<std::size_t>(1, leftCells.size()));
        check(ratio > .8 && ratio < 1.25, "as dense where dim as where bright");
        check(rightRed / rightCount > 1.5 * leftRed / leftCount, "its colour the picture's, brighter where it is");
        // The least budget of all still fits: a curve not divided at all.
        for (const auto least : {std::size_t {16}, std::size_t {17}}) {
            hilbert.pointsPerFrame = least;
            verify(ramp.build(hilbert), least);
        }
        // A wide picture's curve stays on it, where its grid reaches past it.
        Image wide(64, 16);
        for (int y = 0; y < 16; ++y) { for (int x = 0; x < 64; ++x) { wide.set(x, y, {200, 200, 200, 255}); } }
        hilbert.pointsPerFrame = 1024;
        const auto spread = wide.build(hilbert);
        verify(spread, 1024);
        float lowest = 1, highest = -1;
        for (const auto& p : spread.points) {
            if (dark(p)) { continue; }
            lowest = std::min(lowest, p.y);
            highest = std::max(highest, p.y);
        }
        check(lowest >= -.25f && highest <= .25f, "every point on the picture, none in the grid past it");
        // Scattered lit pixels: a cell mostly drawn is drawn in their colour,
        // never the black between them.
        Image speckled(16, 16);
        for (int y = 0; y < 16; ++y) { for (int x = 0; x < 16; ++x) { if ((x + y) % 2 == 0) { speckled.set(x, y, {255, 128, 0, 255}); } } }
        hilbert.pointsPerFrame = 64;
        verify(speckled.build(hilbert), 64);
    }
    std::cout << "RasterBeamBuilder tests passed\n";
}
