#pragma once

#include "PreparedPointFrames.h"
#include <array>
#include <optional>
#include <string_view>

namespace motion {
struct RasterSettings {
    // Outlines round what is lit, horizontal passes over it, or a Hilbert
    // curve over it, as dense as the picture is bright; or a sketch of it, a
    // line wherever it is darker than what is around it, in any light.
    enum class Mode { contours, scanlines, hilbert, sketch };
    Mode mode = Mode::contours;
    // How a Hilbert curve shows how bright the picture is: by how dense it
    // is, for a scope with X and Y alone; or by its colour, the curve even
    // over all that is lit, for one with brightness (XYRGB).
    enum class Shading { density, colour };
    Shading shading = Shading::density;
    double threshold = 0.02;
    // How much of the picture a sketch draws, 0 to 1.
    double lines = 0.5;
    bool invert = false;
    // Outlines drawn as a pen would, rather than along the pixels' edges. A
    // project that doesn't say was made before they could be.
    bool smooth = true;
    int resolution = 256;
    double videoFrameRate = 30;
    std::size_t pointsPerFrame = 4096;

    bool operator==(const RasterSettings&) const = default;

    // What each mode is called in a project and a recipe.
    static constexpr std::array<std::pair<Mode, const char*>, 4> modeNames {{{Mode::contours, "contours"}, {Mode::scanlines, "scanlines"}, {Mode::hilbert, "hilbert"}, {Mode::sketch, "sketch"}}};
    static const char* nameOf(Mode mode) {
        for (const auto& [known, name] : modeNames) { if (known == mode) { return name; } }
        return modeNames.front().second;
    }
    static std::optional<Mode> modeNamed(std::string_view name) {
        for (const auto& [mode, known] : modeNames) { if (name == known) { return mode; } }
        return std::nullopt;
    }

    std::string validate() const {
        if (!std::isfinite(videoFrameRate) || videoFrameRate < 1 || videoFrameRate > 120) { return "Video preparation rate must be between 1 and 120 FPS."; }
        if (mode != Mode::contours && mode != Mode::scanlines && mode != Mode::hilbert && mode != Mode::sketch) { return "Choose a sketch, outlines, scanlines or Hilbert."; }
        if (shading != Shading::density && shading != Shading::colour) { return "Choose density or colour shading."; }
        if (!std::isfinite(threshold) || threshold < 0 || threshold > 1) { return "Image threshold must be between 0 and 1."; }
        if (!std::isfinite(lines) || lines < 0 || lines > 1) { return "How much a sketch draws must be between 0 and 1."; }
        if (resolution < 16 || resolution > 512) { return "Image tracing resolution must be between 16 and 512 pixels."; }
        if (pointsPerFrame < PreparedPointFrames::minimumPointsPerFrame || pointsPerFrame > PreparedPointFrames::maximumPointsPerFrame) {
            return "Each image frame requires 16-16384 beam samples.";
        }
        return {};
    }
};
}
