#pragma once

#include "../model/PlainText.h"
#include "../import/FractalDrawing.h"
#include "../model/GeneratorDrawing.h"
#include "PreparedDrivers.h"
#include <algorithm>
#include <memory>
#include <vector>

// Sources drawn from their clip's own settings, rather than once for them all.
namespace motion {
// What a generator draws with these values of its parameters, once if
// they hold still.
inline std::shared_ptr<const PreparedSource> generatedBy(const Project& project, const GeneratorDefinition& generator, const std::vector<Curve>& parameters, double contentEnd) {
    const auto steady = std::all_of(parameters.begin(), parameters.end(), [](const Curve& curve) { return curve.steady(); });
    std::vector<double> values(parameters.size());
    return generator::clipSource(generator, steady ? 0.0 : contentEnd, project.frameRate, [&](double seconds) {
        for (std::size_t index = 0; index < parameters.size(); ++index) { values[index] = parameters[index].evaluate(seconds); }
        return values;
    });
}
// And an L-system at its clip's depth: keyed, modulated and linked like any
// property.
inline std::shared_ptr<const PreparedSource> grownBy(const Project& project, PreparedDrivers& drivers, const Asset& asset, const Clip& clip, const Composition& scope, const ClipTiming& scopeClock, double contentEnd) {
    const auto stored = clip.properties.find("fractal.depth");
    auto depth = stored != clip.properties.end() ? stored->second : Curve(asset.fractalDepth);
    drivers.drive(depth, scope, scopeClock, clip.id, "fractal.depth", findPropertySpec(fractalPropertySpecs, "fractal.depth"));
    return fractal::clipSource(plainText(asset.data), depth.steady() ? 0.0 : contentEnd, project.frameRate, [&](double seconds) { return depth.evaluate(seconds); });
}
}
