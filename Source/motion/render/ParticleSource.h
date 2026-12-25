#pragma once

#include "../model/Particles.h"
#include "../model/PreparedSource.h"
#include <bit>
#include <map>
#include <memory>
#include <vector>

// Particles as the beam draws them: a drawing for each frame.
namespace motion::particles {
// One of them and the tail behind it, or its dot, as one shape. It goes along
// at the pace the beam takes: evenly over its pieces, then still at its head.
class Streak final : public osci::Shape {
public:
    // `dot`: how long the line a dot is drawn as.
    explicit Streak(const Stroke& stroke, float dot) {
        points.reserve(stroke.points.size());
        for (const auto& point : stroke.points) {
            points.emplace_back(static_cast<float>(point.at.x), static_cast<float>(point.at.y), static_cast<float>(point.at.z), static_cast<float>(point.colour.x), static_cast<float>(point.colour.y), static_cast<float>(point.colour.z));
        }
        if (points.size() == 1) {
            points.push_back(points.front());
            points.back().x += dot;
        }
        const auto pieces = static_cast<float>(points.size() - 1);
        moving = stroke.head && stroke.points.size() > 1 ? pieces / (pieces + 3.2f) : 1.0f;
        float whole = 0;
        for (std::size_t index = 1; index < points.size(); ++index) { whole += std::hypot(points[index].x - points[index - 1].x, points[index].y - points[index - 1].y, points[index].z - points[index - 1].z); }
        len = std::max(whole, dot);
    }
    osci::Point nextVector(float progress) override {
        if (progress >= moving) { return points.back(); }
        const auto at = std::max(0.0f, progress / moving) * static_cast<float>(points.size() - 1);
        const auto index = std::min(static_cast<std::size_t>(at), points.size() - 2);
        const auto share = at - static_cast<float>(index);
        const auto& a = points[index];
        const auto& b = points[index + 1];
        const auto between = [share](float from, float to) { return from + (to - from) * share; };
        return {between(a.x, b.x), between(a.y, b.y), between(a.z, b.z), between(a.r, b.r), between(a.g, b.g), between(a.b, b.b)};
    }
    void scale(float, float, float) override {}
    void translate(float, float, float) override {}
    float length() override { return len; }
    std::unique_ptr<osci::Shape> clone() override { return std::make_unique<Streak>(*this); }
    std::string type() override { return "Streak"; }

private:
    std::vector<osci::Point> points;
    float moving = 1;
};

// One side of a shape one is drawn as.
class Side final : public osci::Shape {
public:
    Side(const Stroke::Point& from, const Stroke::Point& to)
        : a(static_cast<float>(from.at.x), static_cast<float>(from.at.y), static_cast<float>(from.at.z), static_cast<float>(from.colour.x), static_cast<float>(from.colour.y), static_cast<float>(from.colour.z)),
          b(static_cast<float>(to.at.x), static_cast<float>(to.at.y), static_cast<float>(to.at.z), a.r, a.g, a.b) {
        len = std::hypot(b.x - a.x, b.y - a.y, b.z - a.z);
    }
    osci::Point nextVector(float progress) override { return {a.x + (b.x - a.x) * progress, a.y + (b.y - a.y) * progress, a.z + (b.z - a.z) * progress, a.r, a.g, a.b}; }
    void scale(float, float, float) override {}
    void translate(float, float, float) override {}
    float length() override { return len; }
    std::unique_ptr<osci::Shape> clone() override { return std::make_unique<Side>(*this); }
    std::string type() override { return "Line"; }

private:
    osci::Point a, b;
};

inline std::shared_ptr<const PreparedDrawing> drawingOf(const std::vector<Stroke>& strokes, float dot) {
    std::vector<std::unique_ptr<osci::Shape>> shapes;
    // Each gets the time it is due, however long its line is.
    std::vector<double> weights;
    const auto add = [&](std::unique_ptr<osci::Shape> shape, double beam) {
        const auto length = static_cast<double>(shape->length());
        if (!(length > 0)) { return; }
        weights.push_back(beam / length);
        shapes.push_back(std::move(shape));
    };
    for (const auto& stroke : strokes) {
        if (!stroke.shape) {
            add(std::make_unique<Streak>(stroke, dot), stroke.beam);
            continue;
        }
        for (std::size_t index = 1; index < stroke.points.size(); ++index) { add(std::make_unique<Side>(stroke.points[index - 1], stroke.points[index]), stroke.beam / static_cast<double>(stroke.points.size() - 1)); }
    }
    return std::make_shared<const PreparedDrawing>(std::move(shapes), false, weights);
}

// The share of the beam, beside an ordinary object's, at which particles are
// at their brightest.
inline constexpr double enough = .59;

// Every frame of a clip's particles, and how much of the beam's time each
// wants beside an ordinary object's.
struct Drawn {
    std::shared_ptr<const PreparedSource> source;
    std::vector<float> shares;
};

inline std::uint64_t fingerprint(const Swarm& swarm, double until, double frameRate) {
    std::uint64_t result = 14695981039346656037ull;
    const auto add = [&result](double value) {
        const auto bits = std::bit_cast<std::uint64_t>(value == 0 ? 0.0 : value);
        result = (result ^ bits) * 1099511628211ull;
        result ^= result >> 29;
    };
    const auto addAll = [&](const Vec3& value) { add(value.x); add(value.y); add(value.z); };
    add(until);
    add(frameRate);
    for (const auto& numbers : swarm.numbers) {
        for (const auto value : {numbers.trail, numbers.fade, numbers.fadeIn, numbers.endSize, numbers.twinkle, numbers.spin, numbers.beam, static_cast<double>(numbers.look), numbers.flat ? 1.0 : 0.0}) { add(value); }
        addAll(numbers.colour);
        addAll(numbers.ends);
    }
    for (const auto& flight : swarm.flights) {
        for (const auto value : {flight.birth, flight.life, flight.id, flight.gravity, flight.air, flight.wander, flight.wanderSpeed, flight.size, flight.sized, std::isfinite(flight.lands) ? flight.lands : -1.0, static_cast<double>(flight.numbers), static_cast<double>(flight.hops.size())}) { add(value); }
        for (const auto& value : {flight.from, flight.velocity, flight.down, flight.axes[0], flight.axes[1]}) { addAll(value); }
    }
    return result;
}

// The frames up to `until`, at `frameRate`; those still in use somewhere
// aren't made again. Not for the audio thread.
// `inScene`: as lines to be seen in the editor, where a dot has to have a size.
inline std::shared_ptr<const Drawn> drawnFrom(const Swarm& swarm, double until, double frameRate, bool inScene = false) {
    static juce::SpinLock guard;
    static std::map<std::uint64_t, std::weak_ptr<const Drawn>> known;
    const auto key = fingerprint(swarm, until, frameRate) ^ (inScene ? 1 : 0);
    {
        const juce::SpinLock::ScopedLockType lock(guard);
        const auto found = known.find(key);
        const auto kept = found != known.end() ? found->second.lock() : nullptr;
        if (kept != nullptr) { return kept; }
    }
    const auto [rate, count] = contentFrames(until, frameRate);
    auto drawn = std::make_shared<Drawn>();
    std::vector<std::shared_ptr<const PreparedDrawing>> frames;
    frames.reserve(count);
    drawn->shares.reserve(count);
    const auto nothing = std::make_shared<const PreparedDrawing>(std::vector<std::unique_ptr<osci::Shape>> {});
    // A firework just as it is added takes about what any other object does.
    constexpr double usual = 600;
    for (std::size_t frame = 0; frame < count; ++frame) {
        // As they are half way through it: a burst shows on the frame it goes off.
        const auto strokes = strokesAt(swarm, (static_cast<double>(frame) + .5) / rate);
        double beam = 0;
        for (const auto& stroke : strokes) { beam += stroke.beam; }
        frames.push_back(strokes.empty() ? nothing : drawingOf(strokes, inScene ? .012f : 1.0e-3f));
        drawn->shares.push_back(static_cast<float>(std::clamp(beam / usual, 0.0, 8.0)));
    }
    drawn->source = std::make_shared<const PreparedSource>(std::move(frames), rate);
    const juce::SpinLock::ScopedLockType lock(guard);
    std::erase_if(known, [](const auto& entry) { return entry.second.expired(); });
    known[key] = drawn;
    return drawn;
}
}
