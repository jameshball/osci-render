#pragma once

#include "../model/Cancellation.h"
#include "../model/RasterSettings.h"
#include "../render/HilbertCurve.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <numeric>

namespace motion {

// Worker-only raster preparation. Pixel edges form closed, four-connected
// contours; diagonally touching pixels remain separate paths. All vertices are
// retained, so a small point budget fails rather than cutting across corners.
// Or horizontal passes over what is lit; or a Hilbert curve over it (see
// hilbert::curve, as the camera's hatching draws), as finely as the point
// budget allows: one line wherever the picture is lit. By density, its cells
// divided finer where the picture is brighter, drawn in each pixel's hue, so
// it shows its shading by X and Y alone; or by colour, as fine all over, in
// each pixel's colour, for a scope with brightness. Or a sketch: outlines, in
// white, round what is darker than its surroundings (see sketched).
class RasterBeamBuilder {
public:
    struct Result {
        std::vector<PointSample> points;
        std::string error;
        explicit operator bool() const { return error.empty() && !points.empty(); }
    };

    // Tightly packed, straight-alpha RGBA8. Inversion applies to RGB before
    // thresholding and emission; alpha is never inverted. Transparent pixels
    // are always blank. Output uses linear interpolation safely, including the
    // last-to-first seam: travel endpoints have RGB=0 and unchanged geometry.
    static Result build(const std::uint8_t* rgba, std::size_t bytes, int width, int height, const RasterSettings& settings,
            const std::atomic<bool>* cancel = nullptr) {
        if (width < 1 || height < 1 || width > 512 || height > 512 || rgba == nullptr
            || bytes != static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4) {
            return {{}, "Raster must be tightly packed RGBA8, with dimensions between 1 and 512."};
        }
        const auto invalid = settings.validate();
        if (!invalid.empty()) { return {{}, invalid}; }
        if (cancelled(cancel)) { return {{}, "Raster preparation cancelled."}; }
        try {
            const auto sketch = settings.mode == RasterSettings::Mode::sketch;
            const auto pictured = [&](int x, int y) {
                x = std::clamp(x, 0, width - 1);
                y = std::clamp(y, 0, height - 1);
                const auto* pixel = rgba + (static_cast<std::size_t>(y) * width + x) * 4;
                const auto alpha = static_cast<float>(pixel[3]) / 255.0f;
                std::array<float, 3> rgb;
                for (int c = 0; c < 3; ++c) {
                    const auto value = static_cast<float>(pixel[c]) / 255.0f;
                    rgb[static_cast<std::size_t>(c)] = (settings.invert ? 1.0f - value : value) * alpha;
                }
                return rgb;
            };
            // What a line is drawn in: the picture's own colour, or a sketch's white.
            const auto colour = [&](int x, int y) { return sketch ? std::array<float, 3> {1, 1, 1} : pictured(x, y); };
            // How bright each pixel is, and whether it is bright enough to draw.
            std::vector<float> brightness(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
            std::vector<std::uint8_t> mask(brightness.size());
            for (int y = 0; y < height; ++y) {
                if (cancelled(cancel)) { return {{}, "Raster preparation cancelled."}; }
                for (int x = 0; x < width; ++x) {
                    const auto rgb = pictured(x, y);
                    const auto index = static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
                    brightness[index] = 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
                    mask[index] = brightness[index] > 0 && brightness[index] >= settings.threshold;
                }
            }
            if (sketch) {
                std::vector<float> covered(brightness.size());
                for (std::size_t index = 0; index < covered.size(); ++index) { covered[index] = static_cast<float>(rgba[index * 4 + 3]) / 255.0f; }
                mask = sketched(brightness, std::move(covered), width, height, settings.lines);
            }
            const auto lit = [&](int x, int y) {
                return x >= 0 && y >= 0 && x < width && y < height && mask[static_cast<std::size_t>(y) * width + x] != 0;
            };
            std::vector<Path> paths;
            std::size_t minimum = 0;
            // Outlines and scanlines keep every path here, and leave out
            // the least of them after if they don't all fit; a Hilbert curve
            // is made to fit as it's drawn.
            const auto fitsAll = settings.mode != RasterSettings::Mode::hilbert;
            const auto addPath = [&](Path path) {
                // One dark sample at either end; bright vertices include the
                // repeated first vertex for closed paths.
                minimum += path.vertices.size() + 2;
                if (!fitsAll && minimum > settings.pointsPerFrame) { return false; }
                paths.push_back(std::move(path));
                return true;
            };
            if (settings.mode == RasterSettings::Mode::hilbert) {
                // A grid round the picture, single pixels at its finest;
                // dark outside it.
                int deepest = 0;
                while ((1 << deepest) < std::max(width, height)) { ++deepest; }
                const auto cells = static_cast<std::size_t>(1) << deepest;
                const auto density = settings.shading == RasterSettings::Shading::density;
                // By density: how bright each drawn pixel is, stretched
                // between the picture's own darkest and brightest (but the odd
                // pixel), so the curve's density spans its range, then to the
                // power of 1.5, as a line on a scope with brightness would show
                // it. By colour: whether each pixel is drawn, the curve as fine
                // over all of it, its colour showing how bright.
                auto sorted = brightness;
                const auto at = [&](double share) {
                    const auto index = static_cast<std::size_t>(share * static_cast<double>(sorted.size() - 1));
                    std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(index), sorted.end());
                    return sorted[index];
                };
                const auto darkest = at(.01), brightest = at(.99);
                const auto stretched = brightest - darkest > .05f;
                std::vector<float> finest(cells * cells, 0.0f);
                for (int y = 0; y < height; ++y) {
                    for (int x = 0; x < width; ++x) {
                        const auto index = static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
                        if (mask[index] == 0) { continue; }
                        const auto spread = stretched ? std::clamp((brightness[index] - darkest) / (brightest - darkest), 0.0f, 1.0f) : brightness[index];
                        finest[static_cast<std::size_t>(y) * cells + static_cast<std::size_t>(x)] = density ? std::pow(spread, 1.5f) : 1.0f;
                    }
                }
                const auto pyramid = hilbert::Pyramid::of(std::move(finest), deepest, hilbert::Pyramid::Combine::mean);
                // The colour of what each cell draws: the mean of its drawn
                // pixels' (so a cell mostly drawn has their colour, never the
                // black of one between them).
                std::array<std::vector<float>, 3> channels;
                std::vector<float> drawn(cells * cells, 0.0f);
                for (auto& channel : channels) { channel.assign(cells * cells, 0.0f); }
                for (int y = 0; y < height; ++y) {
                    for (int x = 0; x < width; ++x) {
                        if (mask[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] == 0) { continue; }
                        const auto index = static_cast<std::size_t>(y) * cells + static_cast<std::size_t>(x);
                        const auto rgb = colour(x, y);
                        for (std::size_t c = 0; c < 3; ++c) { channels[c][index] = rgb[c]; }
                        drawn[index] = 1;
                    }
                }
                const auto drawnShare = hilbert::Pyramid::of(std::move(drawn), deepest, hilbert::Pyramid::Combine::mean);
                const std::array<hilbert::Pyramid, 3> hues {hilbert::Pyramid::of(std::move(channels[0]), deepest, hilbert::Pyramid::Combine::mean),
                    hilbert::Pyramid::of(std::move(channels[1]), deepest, hilbert::Pyramid::Combine::mean), hilbert::Pyramid::of(std::move(channels[2]), deepest, hilbert::Pyramid::Combine::mean)};
                const auto colourOf = [&](const hilbert::Cell& cell) {
                    const auto share = drawnShare.at(cell.level, cell.row, cell.column);
                    std::array<float, 3> rgb {};
                    for (std::size_t c = 0; c < 3; ++c) { rgb[c] = share > 0 ? hues[c].at(cell.level, cell.row, cell.column) / share : 0.0f; }
                    return rgb;
                };
                // Whether a cell of the curve is drawn: by density, bright
                // enough to show (so near black isn't scribbled over); by
                // colour, mostly drawn.
                constexpr float faintest = .02f;
                const auto shows = [&](const hilbert::Cell& cell) { return pyramid.at(cell.level, cell.row, cell.column) >= (density ? faintest : .5f); };
                // As fine as the picture asks, or less, evenly, to fit the
                // budget: each cell drawn a sample, each run two more. Not
                // divided at all if need be, so even the least budget fits.
                const auto count = [&](double gain) {
                    std::size_t samples = 0;
                    bool open = false;
                    hilbert::adaptive(pyramid, gain, 1, [&](const hilbert::Cell& cell) {
                        const auto drawn = shows(cell);
                        samples += drawn ? (open ? 1 : 3) : 0;
                        open = drawn;
                        return samples <= settings.pointsPerFrame;
                    }, 0);
                    return samples;
                };
                const auto gain = hilbert::fitting(settings.pointsPerFrame, count);
                if (!gain.has_value()) { return tooComplex(); }
                if (cancelled(cancel)) { return {{}, "Raster preparation cancelled."}; }
                // A cell's point, kept inside the picture: a coarse cell over
                // its edge has its middle outside it.
                const auto inside = [&](const hilbert::Cell& cell) {
                    return Vertex {std::clamp(cell.x, .5, width - .5), std::clamp(cell.y, .5, height - .5)};
                };
                Path path;
                path.fullHue = density;
                bool fits = true;
                hilbert::adaptive(pyramid, *gain, 1, [&](const hilbert::Cell& cell) {
                    if (shows(cell)) {
                        // Coarse cells over the picture's edge can come to one
                        // place: a step of no length goes nowhere.
                        const auto vertex = inside(cell);
                        if (!path.vertices.empty() && path.vertices.back().x == vertex.x && path.vertices.back().y == vertex.y) { return; }
                        path.vertices.push_back(vertex);
                        path.colours.push_back(colourOf(cell));
                        return;
                    }
                    if (!path.vertices.empty() && fits) { fits = addPath(std::move(path)); }
                    path = {};
                    path.fullHue = density;
                }, 0);
                if (!path.vertices.empty() && fits) { fits = addPath(std::move(path)); }
                if (!fits) { return tooComplex(); }
            } else if (settings.mode == RasterSettings::Mode::scanlines) {
                for (int y = 0; y < height; ++y) {
                    if (cancelled(cancel)) { return {{}, "Raster preparation cancelled."}; }
                    const int direction = (y & 1) == 0 ? 1 : -1;
                    int x = direction == 1 ? 0 : width - 1;
                    while (x >= 0 && x < width) {
                        if (!lit(x, y)) { x += direction; continue; }
                        const int first = x;
                        while (x + direction >= 0 && x + direction < width && lit(x + direction, y)) { x += direction; }
                        Path path;
                        path.vertices.push_back({first + 0.5, y + 0.5});
                        if (x != first) { path.vertices.push_back({x + 0.5, y + 0.5}); }
                        addPath(std::move(path));
                        x += direction;
                    }
                }
            } else {
                // Four outgoing-edge bits per grid vertex, not a graph of
                // heap-allocated pixel nodes. At 512x512 this is 263169 bytes.
                const int stride = width + 1;
                std::vector<std::uint8_t> edges(static_cast<std::size_t>(stride) * (height + 1));
                const auto edge = [&](int x, int y, int direction) { edges[static_cast<std::size_t>(y) * stride + x] |= static_cast<std::uint8_t>(1u << direction); };
                for (int y = 0; y < height; ++y) {
                    if (cancelled(cancel)) { return {{}, "Raster preparation cancelled."}; }
                    for (int x = 0; x < width; ++x) {
                        if (!lit(x, y)) { continue; }
                        if (!lit(x, y - 1)) { edge(x, y, 0); }
                        if (!lit(x + 1, y)) { edge(x + 1, y, 1); }
                        if (!lit(x, y + 1)) { edge(x + 1, y + 1, 2); }
                        if (!lit(x - 1, y)) { edge(x, y + 1, 3); }
                    }
                }
                constexpr std::array<int, 4> dx {1, 0, -1, 0}, dy {0, 1, 0, -1};
                for (int startY = 0; startY <= height; ++startY) {
                    if (cancelled(cancel)) { return {{}, "Raster preparation cancelled."}; }
                    for (int startX = 0; startX <= width; ++startX) {
                        auto& available = edges[static_cast<std::size_t>(startY) * stride + startX];
                        while (available != 0) {
                            int direction = 0;
                            while ((available & (1u << direction)) == 0) { ++direction; }
                            const int initialDirection = direction;
                            int x = startX, y = startY;
                            Path path;
                            path.contour = true;
                            path.vertices.push_back({static_cast<double>(x), static_cast<double>(y)});
                            std::size_t steps = 0;
                            do {
                                edges[static_cast<std::size_t>(y) * stride + x] &= static_cast<std::uint8_t>(~(1u << direction));
                                x += dx[static_cast<std::size_t>(direction)];
                                y += dy[static_cast<std::size_t>(direction)];
                                if ((++steps & 255) == 0 && cancelled(cancel)) { return {{}, "Raster preparation cancelled."}; }
                                if (x == startX && y == startY) { break; }
                                const auto nextEdges = edges[static_cast<std::size_t>(y) * stride + x];
                                int nextDirection = -1;
                                // Keep foreground on the right, splitting diagonal contacts.
                                for (const int turn : {1, 0, 3, 2}) {
                                    const int candidate = (direction + turn) & 3;
                                    if ((nextEdges & (1u << candidate)) != 0) { nextDirection = candidate; break; }
                                }
                                if (nextDirection < 0) { return {{}, "Invalid raster contour topology."}; }
                                if (nextDirection != direction) { path.vertices.push_back({static_cast<double>(x), static_cast<double>(y)}); }
                                direction = nextDirection;
                            } while (true);
                            // A start in a straight run is redundant; remove it
                            // before closing, retaining all actual corners.
                            if (direction == initialDirection && path.vertices.size() > 1) { path.vertices.erase(path.vertices.begin()); }
                            path.vertices.push_back(path.vertices.front());
                            // A speck of a pixel or two in a sketch is noise.
                            if (sketch && steps < 8) { continue; }
                            if (sketch || settings.smooth) {
                                path.vertices = rounded(path.vertices);
                                path.smooth = true;
                            }
                            addPath(std::move(path));
                        }
                    }
                }
            }
            if (fitsAll && minimum > settings.pointsPerFrame) {
                paths = fitted(std::move(paths), settings.pointsPerFrame);
                minimum = 0;
                for (const auto& path : paths) { minimum += path.vertices.size() + 2; }
            }
            if (paths.empty()) { return {std::vector<PointSample>(settings.pointsPerFrame), {}}; }

            struct Segment { std::size_t path, vertex, extra = 0; double length = 0, fraction = 0; };
            std::vector<Segment> segments;
            double totalLength = 0;
            for (std::size_t p = 0; p < paths.size(); ++p) {
                const auto& vertices = paths[p].vertices;
                for (std::size_t v = 1; v < vertices.size(); ++v) {
                    const auto length = std::hypot(vertices[v].x - vertices[v - 1].x, vertices[v].y - vertices[v - 1].y);
                    segments.push_back({p, v - 1, 0, length, 0});
                    totalLength += length;
                }
            }
            const auto remaining = settings.pointsPerFrame - minimum;
            if (segments.empty()) {
                // Isolated scanline pixels have zero geometric length. Dwell
                // evenly, with deterministic remainder order.
                for (std::size_t p = 0; p < paths.size(); ++p) { paths[p].dwell = remaining / paths.size() + (p < remaining % paths.size() ? 1 : 0); }
            } else {
                std::size_t assigned = 0;
                for (auto& segment : segments) {
                    const auto quota = static_cast<double>(remaining) * segment.length / totalLength;
                    segment.extra = static_cast<std::size_t>(std::floor(quota));
                    segment.fraction = quota - static_cast<double>(segment.extra);
                    assigned += segment.extra;
                }
                std::vector<std::size_t> order(segments.size());
                std::iota(order.begin(), order.end(), 0);
                std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return segments[a].fraction > segments[b].fraction; });
                for (std::size_t i = 0; i < remaining - assigned; ++i) { ++segments[order[i]].extra; }
            }
            std::vector<PointSample> output;
            output.reserve(settings.pointsPerFrame);
            const auto emit = [&](Vertex point, const std::array<float, 3>& rgb) {
                const auto scale = 2.0 / static_cast<double>(std::max(width, height));
                output.push_back({static_cast<float>((point.x - width * 0.5) * scale),
                    static_cast<float>((height * 0.5 - point.y) * scale), 0, rgb[0], rgb[1], rgb[2]});
            };
            // A Hilbert curve shows brightness by how dense it is, so it is
            // drawn in each pixel's hue at full brightness.
            const auto shown = [](const Path& path, std::array<float, 3> rgb) {
                const auto most = std::max({rgb[0], rgb[1], rgb[2]});
                if (!path.fullHue || !(most > 0)) { return rgb; }
                return std::array<float, 3> {rgb[0] / most, rgb[1] / most, rgb[2] / most};
            };
            std::size_t segmentIndex = 0;
            for (const auto& path : paths) {
                if (cancelled(cancel)) { return {{}, "Raster preparation cancelled."}; }
                emit(path.vertices.front(), {0, 0, 0});
                if (path.vertices.size() == 1) {
                    const auto point = path.vertices.front();
                    const auto rgb = shown(path, path.colours.empty() ? colour(static_cast<int>(point.x), static_cast<int>(point.y)) : path.colours.front());
                    for (std::size_t i = 0; i <= path.dwell; ++i) { emit(point, rgb); }
                } else {
                    for (std::size_t v = 1; v < path.vertices.size(); ++v) {
                        const auto& segment = segments[segmentIndex++];
                        const auto a = path.vertices[v - 1], b = path.vertices[v];
                        const auto ux = (b.x - a.x) / segment.length, uy = (b.y - a.y) / segment.length;
                        const auto segmentColour = [&](double distance) {
                            // A Hilbert curve's colours are its cells', from one to the next.
                            if (!path.colours.empty()) {
                                const auto share = static_cast<float>(std::clamp(distance / segment.length, 0.0, 1.0));
                                const auto& from = path.colours[v - 1];
                                const auto& to = path.colours[v];
                                return shown(path, {from[0] + (to[0] - from[0]) * share, from[1] + (to[1] - from[1]) * share, from[2] + (to[2] - from[2]) * share});
                            }
                            // Just inside the edge; further in from a smoothed
                            // one, which strays from it by up to a pixel, or as
                            // far as there is anything, where it is that thin.
                            if (path.smooth) {
                                const auto x = a.x + ux * distance, y = a.y + uy * distance;
                                const auto within = [&](double inset) { return std::pair {static_cast<int>(std::floor(x - uy * inset)), static_cast<int>(std::floor(y + ux * inset))}; };
                                for (const auto inset : {1.25, .75, .25, -.25, -.75}) {
                                    const auto [column, row] = within(inset);
                                    if (lit(column, row)) { return shown(path, colour(column, row)); }
                                }
                                // Rounding a lone pixel's corner: the nearest there is.
                                const auto [column, row] = within(0);
                                auto nearest = std::pair {column, row};
                                auto least = std::numeric_limits<double>::infinity();
                                for (int down = -1; down <= 1; ++down) {
                                    for (int across = -1; across <= 1; ++across) {
                                        const auto away = std::hypot(column + across + .5 - x, row + down + .5 - y);
                                        if (away >= least || !lit(column + across, row + down)) { continue; }
                                        least = away;
                                        nearest = {column + across, row + down};
                                    }
                                }
                                return shown(path, colour(nearest.first, nearest.second));
                            }
                            const auto inset = path.contour ? 0.25 : 0.0;
                            distance = std::clamp(distance, inset, segment.length - inset);
                            return shown(path, colour(static_cast<int>(std::floor(a.x + ux * distance - uy * inset)),
                                static_cast<int>(std::floor(a.y + uy * distance + ux * inset))));
                        };
                        // Emit each corner once, using its outgoing foreground.
                        for (std::size_t i = 0; i <= segment.extra; ++i) {
                            const auto distance = segment.length * static_cast<double>(i) / static_cast<double>(segment.extra + 1);
                            emit({a.x + ux * distance, a.y + uy * distance}, segmentColour(distance));
                        }
                        if (v + 1 == path.vertices.size()) { emit(b, segmentColour(segment.length)); }
                    }
                }
                emit(path.vertices.back(), {0, 0, 0});
            }
            if (cancelled(cancel)) { return {{}, "Raster preparation cancelled."}; }
            return {std::move(output), {}};
        } catch (const std::bad_alloc&) {
            return {{}, "Not enough memory to prepare raster geometry."};
        }
    }

private:
    struct Vertex { double x, y; };
    // A path's corners; for a Hilbert curve, each corner's colour too.
    struct Path { std::vector<Vertex> vertices; std::vector<std::array<float, 3>> colours; bool contour = false, smooth = false; std::size_t dwell = 0; bool fullHue = false; };
    // What a sketch marks: where the picture, a little softened, is darker than
    // the wider softening of it. By ratio, so a dim room draws as a bright one
    // does; more than a faint difference, so a plain wall stays empty; and no
    // more than a share of the picture, so a busy one keeps its strongest marks.
    // `covered` is how much of each pixel there is: a cut-out's edge is marked,
    // but the empty bands round a picture that isn't square are no part of it.
    static std::vector<std::uint8_t> sketched(const std::vector<float>& brightness, std::vector<float> covered, int width, int height, double lines) {
        const auto scale = std::max(width, height) / 256.0;
        const auto closeBy = std::max(1, static_cast<int>(std::lround(scale))), further = std::max(2, static_cast<int>(std::lround(3 * scale)));
        const auto softened = [&](int radius, int passes) {
            auto light = brightness, cover = covered;
            for (int pass = 0; pass < passes; ++pass) {
                soften(light, width, height, radius);
                soften(cover, width, height, radius);
            }
            for (std::size_t index = 0; index < light.size(); ++index) { light[index] = cover[index] > 1.0e-3f ? light[index] / cover[index] : 0.0f; }
            return light;
        };
        const auto fine = softened(closeBy, 1), wide = softened(further, 2);
        constexpr float dimmest = .05f;
        std::vector<float> darker(brightness.size(), -1.0f), ranked;
        ranked.reserve(brightness.size());
        for (std::size_t index = 0; index < darker.size(); ++index) {
            if (!(covered[index] > .5f)) { continue; }
            darker[index] = std::log((wide[index] + dimmest) / (fine[index] + dimmest));
            ranked.push_back(darker[index]);
        }
        std::vector<std::uint8_t> marked(darker.size(), 0);
        if (ranked.empty()) { return marked; }
        // At half: a tenth of the picture, and a difference of a 28th.
        const auto share = .02 + .16 * lines;
        const auto faintest = static_cast<float>(.036 * std::pow(4.0, .5 - lines));
        const auto kept = ranked.begin() + static_cast<std::ptrdiff_t>((1 - share) * static_cast<double>(ranked.size() - 1));
        std::nth_element(ranked.begin(), kept, ranked.end());
        const auto least = std::max(faintest, *kept);
        for (std::size_t index = 0; index < marked.size(); ++index) { marked[index] = darker[index] > least; }
        const auto there = [&](int x, int y) {
            return x >= 0 && y >= 0 && x < width && y < height && covered[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] > .5f;
        };
        int left = width, right = -1, top = height, bottom = -1;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                if (!there(x, y)) { continue; }
                left = std::min(left, x);
                right = std::max(right, x);
                top = std::min(top, y);
                bottom = std::max(bottom, y);
            }
        }
        // All of a rectangle is a picture; anything less has been cut out.
        if (ranked.size() == static_cast<std::size_t>(right - left + 1) * static_cast<std::size_t>(bottom - top + 1)) { return marked; }
        for (int y = top; y <= bottom; ++y) {
            for (int x = left; x <= right; ++x) {
                if (there(x, y) && !(there(x - closeBy, y) && there(x + closeBy, y) && there(x, y - closeBy) && there(x, y + closeBy)
                        && there(x - closeBy, y - closeBy) && there(x + closeBy, y - closeBy) && there(x - closeBy, y + closeBy) && there(x + closeBy, y + closeBy))) {
                    marked[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] = 1;
                }
            }
        }
        return marked;
    }
    // A closed outline along pixel edges as a pen would draw it: taken from the
    // middle of one pixel's edge to the middle of the next, so a slope is a
    // slope rather than steps, and each evened out between its neighbours.
    static std::vector<Vertex> rounded(const std::vector<Vertex>& corners) {
        std::vector<Vertex> middles;
        for (std::size_t index = 1; index < corners.size(); ++index) {
            const auto a = corners[index - 1], b = corners[index];
            const auto length = static_cast<int>(std::lround(std::abs(b.x - a.x) + std::abs(b.y - a.y)));
            for (int step = 0; step < length; ++step) {
                const auto share = (step + .5) / length;
                middles.push_back({a.x + (b.x - a.x) * share, a.y + (b.y - a.y) * share});
            }
        }
        const auto count = middles.size();
        std::vector<Vertex> even(count), kept;
        // Enough for a slope of one in five to run straight.
        for (int pass = 0; pass < 5; ++pass) {
            for (std::size_t index = 0; index < count; ++index) {
                const auto& before = middles[(index + count - 1) % count];
                const auto& at = middles[index];
                const auto& after = middles[(index + 1) % count];
                even[index] = {(before.x + 2 * at.x + after.x) / 4, (before.y + 2 * at.y + after.y) / 4};
            }
            std::swap(middles, even);
        }
        std::swap(middles, even);
        // As few corners as keep within a thirtieth of a pixel of it: the beam
        // stops a moment at each, so more than it needs would show as beads.
        constexpr std::size_t longest = 32;
        for (std::size_t from = 0; from < count;) {
            kept.push_back(even[from]);
            auto to = from + 1;
            while (to < count && to + 1 - from <= longest) {
                const auto& a = even[from];
                const auto& b = even[(to + 1) % count];
                const auto length = std::hypot(b.x - a.x, b.y - a.y);
                bool straight = length > 0;
                for (auto index = from + 1; straight && index <= to; ++index) { straight = std::abs((b.x - a.x) * (even[index].y - a.y) - (b.y - a.y) * (even[index].x - a.x)) / length < .03; }
                if (!straight) { break; }
                ++to;
            }
            from = to;
        }
        if (kept.size() < 3) { return corners; }
        kept.push_back(kept.front());
        return kept;
    }
    // Each value the mean of those within `radius` of it, twice over (so the
    // spread is round), across and then down.
    static void soften(std::vector<float>& values, int width, int height, int radius) {
        std::vector<float> line;
        const auto along = [&](std::size_t start, std::size_t step, int count) {
            line.resize(static_cast<std::size_t>(count));
            const auto at = [&](int index) -> float& { return values[start + static_cast<std::size_t>(std::clamp(index, 0, count - 1)) * step]; };
            for (int pass = 0; pass < 2; ++pass) {
                double sum = 0;
                for (int index = -radius; index <= radius; ++index) { sum += at(index); }
                for (int index = 0; index < count; ++index) {
                    line[static_cast<std::size_t>(index)] = static_cast<float>(sum / (2 * radius + 1));
                    sum += static_cast<double>(at(index + radius + 1)) - at(index - radius);
                }
                for (int index = 0; index < count; ++index) { at(index) = line[static_cast<std::size_t>(index)]; }
            }
        };
        for (int y = 0; y < height; ++y) { along(static_cast<std::size_t>(y) * static_cast<std::size_t>(width), 1, width); }
        for (int x = 0; x < width; ++x) { along(static_cast<std::size_t>(x), static_cast<std::size_t>(width), height); }
    }
    // The paths that draw a picture best in `budget` points: the longest
    // first, the rest left out, a share kept over to draw along them. One
    // path too long alone keeps every so many of its corners.
    static std::vector<Path> fitted(std::vector<Path> paths, std::size_t budget) {
        const auto room = std::max<std::size_t>(budget - budget / 8, 4);
        std::vector<double> lengths(paths.size(), 0);
        for (std::size_t index = 0; index < paths.size(); ++index) {
            const auto& vertices = paths[index].vertices;
            for (std::size_t v = 1; v < vertices.size(); ++v) { lengths[index] += std::hypot(vertices[v].x - vertices[v - 1].x, vertices[v].y - vertices[v - 1].y); }
        }
        std::vector<std::size_t> order(paths.size());
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return lengths[a] > lengths[b]; });
        std::vector<bool> kept(paths.size(), false);
        std::size_t used = 0;
        for (const auto index : order) {
            const auto cost = paths[index].vertices.size() + 2;
            if (used + cost > room) { continue; }
            kept[index] = true;
            used += cost;
        }
        if (used == 0 && !order.empty()) {
            auto& longest = paths[order.front()];
            const auto wanted = std::max<std::size_t>(room - 2, 2);
            const auto step = (longest.vertices.size() + wanted - 1) / wanted;
            std::vector<Vertex> fewer;
            for (std::size_t v = 0; v < longest.vertices.size() && fewer.size() + 1 < wanted; v += step) { fewer.push_back(longest.vertices[v]); }
            // A closed outline still closes.
            if (longest.contour && !fewer.empty()) { fewer.push_back(fewer.front()); } else if (!longest.vertices.empty()) { fewer.push_back(longest.vertices.back()); }
            longest.vertices = std::move(fewer);
            kept[order.front()] = true;
        }
        std::vector<Path> result;
        for (std::size_t index = 0; index < paths.size(); ++index) {
            if (kept[index]) { result.push_back(std::move(paths[index])); }
        }
        return result;
    }
    static Result tooComplex() { return {{}, "Raster is too complex for this point budget. Increase samples, reduce resolution, or simplify the image."}; }
};
}
