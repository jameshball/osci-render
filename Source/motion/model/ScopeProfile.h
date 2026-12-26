#pragma once

#include <array>
#include <cmath>
#include <string_view>

namespace motion {
// Timing calibration for the display the beam drives. Every jump holds the
// beam dark for the dwell at both ends, moves it at the travel rate per unit
// of screen distance, then waits the settle time before the next stroke
// lights, so slow scopes and galvos arrive before they draw.
//
// A display with no brightness input (`xyOnly`: X and Y alone) can't go
// dark: every sample shows, so the beam never waits, jumps as fast as the
// travel allows, and shows how bright a line is by how long it takes to
// draw it rather than by its colour.
struct ScopeProfile {
    static constexpr double maximumDwellMicros = 1000, maximumTravelMicrosPerUnit = 2000, maximumSettleMicros = 2000;
    double dwellMicros = 12;
    double travelMicrosPerUnit = 30;
    double settleMicros = 0;
    bool xyOnly = false;
    // Works out which thing is drawn after which afresh for every frame, rather
    // than keeping to the last frame's order. What moves flickers more, but
    // projects from before it was kept look as they were made.
    bool freshOrder = false;

    bool operator==(const ScopeProfile&) const = default;
    bool valid() const {
        const auto within = [](double value, double maximum) { return std::isfinite(value) && value >= 0 && value <= maximum; };
        return within(dwellMicros, maximumDwellMicros) && within(travelMicrosPerUnit, maximumTravelMicrosPerUnit) && within(settleMicros, maximumSettleMicros);
    }
};

struct ScopeProfilePreset {
    std::string_view name;
    ScopeProfile profile;
};

// Timings alone: a preset leaves whether the display is XY only as it is.
inline constexpr std::array<ScopeProfilePreset, 3> scopeProfilePresets {{
    {"Analog scope", {12, 30, 0}},
    {"Laser (slow galvo)", {100, 400, 150}},
    {"Fast vector", {4, 10, 0}},
}};
}
