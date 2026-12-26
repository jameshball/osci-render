#pragma once

#include "../model/Particles.h"
#include "../model/PreparedSource.h"
#include "../../../modules/osci_file_import/third_party/chinese_postman/ParallelWork.h"
#include <atomic>
#include <bit>
#include <functional>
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
        double whole = 0;
        if (stroke.even) {
            for (std::size_t index = 1; index < stroke.points.size(); ++index) { whole += (stroke.points[index].at - stroke.points[index - 1].at).length(); }
            if (!(whole > 0)) { continue; }
        }
        for (std::size_t index = 1; index < stroke.points.size(); ++index) {
            const auto share = stroke.even ? (stroke.points[index].at - stroke.points[index - 1].at).length() / whole : 1.0 / static_cast<double>(stroke.points.size() - 1);
            add(std::make_unique<Side>(stroke.points[index - 1], stroke.points[index]), stroke.beam * share);
        }
    }
    // Between them they are as long as an ordinary object's lines, however many
    // there are, so what is drawn beside them keeps its part of the beam; how
    // much more or less they want is their share (see Drawn).
    constexpr double ordinary = 12;
    double whole = 0;
    for (const auto& stroke : strokes) { whole += stroke.beam; }
    for (auto& weight : weights) { weight *= ordinary / whole; }
    std::size_t held = 0;
    for (const auto& stroke : strokes) { held += stroke.shape ? 0 : stroke.points.size() * sizeof(osci::Point); }
    auto drawing = std::make_shared<PreparedDrawing>(std::move(shapes), false, weights);
    drawing->holds(held);
    return drawing;
}

namespace detail {
inline double distanceTo(const Vec3& from, const Vec3& to, const Vec3& point) {
    const auto along = to - from, out = point - from;
    const auto squared = along.x * along.x + along.y * along.y + along.z * along.z;
    const auto share = squared > 1.0e-18 ? std::clamp((out.x * along.x + out.y * along.y + out.z * along.z) / squared, 0.0, 1.0) : 0.0;
    return (out - along * share).length();
}
inline double distanceTo(const std::vector<Vec3>& line, const Vec3& point) {
    auto least = std::numeric_limits<double>::infinity();
    for (std::size_t index = 1; index < line.size(); ++index) { least = std::min(least, distanceTo(line[index - 1], line[index], point)); }
    return least;
}
// The corners a line needs to stay within `away` of how it was.
inline void corners(const std::vector<Vec3>& line, std::size_t from, std::size_t to, double away, std::vector<bool>& kept) {
    std::vector<std::pair<std::size_t, std::size_t>> parts {{from, to}};
    while (!parts.empty()) {
        const auto [first, last] = parts.back();
        parts.pop_back();
        double most = away;
        std::size_t farthest = 0;
        for (auto index = first + 1; index < last; ++index) {
            const auto distance = distanceTo(line[first], line[last], line[index]);
            if (distance > most) {
                most = distance;
                farthest = index;
            }
        }
        if (farthest == 0) { continue; }
        kept[farthest] = true;
        parts.push_back({first, farthest});
        parts.push_back({farthest, last});
    }
}
}

// A drawing as each of them is drawn: turned as `posed` turns it, about its
// middle, and with few enough corners for `many` to be drawn at once: those
// that show least go first. Null where there is nothing to draw.
inline std::shared_ptr<const Figure> figureOf(const PreparedSource& source, std::size_t frame, const std::function<Vec3(Vec3)>& posed, double many = 1) {
    const auto most = static_cast<std::size_t>(std::clamp(1000 / std::max(1.0, many), 10.0, 40.0));
    std::vector<std::vector<Vec3>> lines;
    const auto at = [&posed](const osci::Point& point) { return posed({point.x, point.y, point.z}); };
    if (const auto* drawing = source.drawingAt(frame); drawing != nullptr) {
        for (std::size_t index = 0; index < drawing->shapeCount(); ++index) {
            auto* shape = drawing->shape(index);
            if (shape == nullptr || !(shape->length() > 0)) { continue; }
            const auto start = at(shape->nextVector(0));
            if (lines.empty() || (lines.back().back() - start).length() > 1.0e-4) { lines.push_back({start}); }
            const auto pieces = shape->type() == "Line" ? 1 : 12;
            for (int piece = 1; piece <= pieces; ++piece) { lines.back().push_back(at(shape->nextVector(static_cast<float>(piece) / static_cast<float>(pieces)))); }
        }
    } else if (source.pointFrames() != nullptr) {
        constexpr int samples = 256;
        auto dark = true;
        for (int sample = 0; sample < samples; ++sample) {
            const auto point = source.sampleFrame(frame, static_cast<double>(sample) / samples, 1.0 / samples);
            const auto lit = point.r + point.g + point.b > 0;
            if (lit && dark) { lines.emplace_back(); }
            if (lit) { lines.back().push_back(at(point)); }
            dark = !lit;
        }
    }
    std::erase_if(lines, [](const auto& line) { return line.size() < 2 || std::any_of(line.begin(), line.end(), [](const Vec3& point) { return !std::isfinite(point.x + point.y + point.z); }); });
    if (lines.empty()) { return nullptr; }
    Vec3 low = lines.front().front(), high = low;
    for (const auto& line : lines) {
        for (const auto& point : line) {
            low = {std::min(low.x, point.x), std::min(low.y, point.y), std::min(low.z, point.z)};
            high = {std::max(high.x, point.x), std::max(high.y, point.y), std::max(high.z, point.z)};
        }
    }
    const auto middle = (low + high) * .5;
    double reach = 0;
    for (const auto& line : lines) {
        for (const auto& point : line) { reach = std::max(reach, (point - middle).length()); }
    }
    if (!(reach > 1.0e-9)) { return nullptr; }
    for (auto& line : lines) {
        for (auto& point : line) { point = (point - middle) * (1 / reach); }
        // One that closes starts at a corner, so where it starts isn't one more.
        if (line.size() > 3 && (line.front() - line.back()).length() < 1.0e-4) {
            line.pop_back();
            std::rotate(line.begin(), std::max_element(line.begin(), line.end(), [](const Vec3& a, const Vec3& b) { return a.length() < b.length(); }), line.end());
            line.push_back(line.front());
        }
    }
    const auto lengthOf = [](const std::vector<Vec3>& line) {
        double length = 0;
        for (std::size_t index = 1; index < line.size(); ++index) { length += (line[index] - line[index - 1]).length(); }
        return length;
    };
    // The longest of very many: the rest are too small to be seen.
    if (lines.size() > most) {
        std::stable_sort(lines.begin(), lines.end(), [&](const auto& a, const auto& b) { return lengthOf(a) > lengthOf(b); });
        lines.resize(most);
    }
    auto figure = std::make_shared<Figure>();
    for (double away = .004;; away *= 1.5) {
        figure->lines.clear();
        std::size_t sides = 0;
        for (const auto& line : lines) {
            // Too small to be seen by now, unless it is all there is.
            const auto speck = std::all_of(line.begin(), line.end(), [&](const Vec3& point) { return (point - line.front()).length() <= away; });
            if (speck && lines.size() > 1) { continue; }
            std::vector<bool> kept(line.size(), false);
            kept.front() = kept.back() = true;
            detail::corners(line, 0, line.size() - 1, away, kept);
            std::vector<Vec3> simpler;
            for (std::size_t index = 0; index < line.size(); ++index) {
                if (kept[index]) { simpler.push_back(line[index]); }
            }
            sides += simpler.size() - 1;
            figure->lines.push_back(std::move(simpler));
        }
        if (sides <= most || away > 1) { break; }
    }
    // Two edges of one stroke are too close to tell apart when it is this small.
    std::vector<std::vector<Vec3>> apart;
    for (auto& line : figure->lines) {
        const auto drawn = std::any_of(apart.begin(), apart.end(), [&line](const auto& kept) {
            return std::all_of(line.begin(), line.end(), [&kept](const Vec3& point) { return detail::distanceTo(kept, point) < .04; })
                && std::all_of(kept.begin(), kept.end(), [&line](const Vec3& point) { return detail::distanceTo(line, point) < .04; });
        });
        if (!drawn) { apart.push_back(std::move(line)); }
    }
    figure->lines = std::move(apart);
    for (const auto& line : figure->lines) { figure->length += lengthOf(line); }
    return figure->length > 0 ? figure : nullptr;
}

// The share of the beam, beside an ordinary object's, at which particles are
// at their brightest.
inline constexpr double enough = .59;

// A clip's particles as they are drawn. A drawing for every frame of a long
// clip would fill the memory: then `source` holds only some of them, to stand
// in for the rest until each is made (see PreparedClip::exactDrawing).
struct Drawn {
    std::shared_ptr<const PreparedSource> source;
    // How much of the beam's time each frame wants beside an ordinary
    // object's; none in the editor's shapes, which the beam doesn't draw.
    std::vector<float> shares;
    double rate = 60;
    std::size_t count = 1;
    // Every one of them there will be, when `source` hasn't a drawing of each frame.
    std::shared_ptr<const Swarm> swarm;
    // How long the line a dot is drawn as.
    float dot = 1.0e-3f;

    std::size_t frameAt(double seconds) const {
        if (count <= 1 || !std::isfinite(seconds)) { return 0; }
        return std::min(count - 1, static_cast<std::size_t>(std::max(0.0, frameNumber(seconds, static_cast<double>(count) / rate, rate))));
    }
    double shareAt(double seconds) const { return shares.empty() ? 1.0 : shares[std::min(frameAt(seconds), shares.size() - 1)]; }
    // The drawing of the frame `seconds` falls in, made now where it isn't kept.
    // Not for the audio thread.
    std::shared_ptr<const PreparedDrawing> drawingAt(double seconds) const {
        if (swarm == nullptr) { return source->sharedDrawingAt(source->frameIndex(seconds)); }
        // As they are half way through it: a burst shows on the frame it goes off.
        return drawingOf(strokesAt(*swarm, (static_cast<double>(frameAt(seconds)) + .5) / rate), dot);
    }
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
    add(swarm.period);
    add(frameRate);
    if (swarm.figure != nullptr) {
        for (const auto& line : swarm.figure->lines) {
            add(static_cast<double>(line.size()));
            for (const auto& point : line) { addAll(point); }
        }
    }
    for (const auto& numbers : swarm.numbers) {
        for (const auto value : {numbers.trail, numbers.fade, numbers.fadeIn, numbers.endSize, numbers.twinkle, numbers.spin, numbers.beam, numbers.bounce, static_cast<double>(numbers.look), numbers.flat ? 1.0 : 0.0}) { add(value); }
        addAll(numbers.colour);
        addAll(numbers.ends);
    }
    for (const auto& flight : swarm.flights) {
        for (const auto value : {flight.birth, flight.life, flight.id, flight.gravity, flight.air, flight.wander, flight.wanderSpeed, flight.size, flight.sized, std::isfinite(flight.lands) ? flight.lands : -1.0, static_cast<double>(flight.numbers), static_cast<double>(flight.hops.size())}) { add(value); }
        for (const auto& value : {flight.from, flight.velocity, flight.down, flight.axes[0], flight.axes[1], flight.axes[2]}) { addAll(value); }
    }
    return result;
}

// The frames up to `until`, at `frameRate`; what is still in use somewhere
// isn't made again. Not for the audio thread.
// `inScene`: as lines to be seen in the editor, where a dot has to have a size
// and each frame is made as it is looked at.
inline std::shared_ptr<const Drawn> drawnFrom(Swarm swarm, double until, double frameRate, bool inScene = false) {
    static juce::SpinLock guard;
    static std::map<std::uint64_t, std::weak_ptr<const Drawn>> known;
    const auto key = fingerprint(swarm, until, frameRate) ^ (inScene ? 1 : 0);
    {
        const juce::SpinLock::ScopedLockType lock(guard);
        const auto found = known.find(key);
        const auto kept = found != known.end() ? found->second.lock() : nullptr;
        if (kept != nullptr) { return kept; }
    }
    auto drawn = std::make_shared<Drawn>();
    const auto span = std::isfinite(until) && until > 0 ? until : 0.0;
    drawn->rate = std::isfinite(frameRate) && frameRate > 0 ? frameRate : 60.0;
    drawn->count = static_cast<std::size_t>(std::floor(span * drawn->rate)) + 1;
    drawn->swarm = std::make_shared<const Swarm>(std::move(swarm));
    drawn->dot = inScene ? .012f : 1.0e-3f;
    std::size_t kept = std::min<std::size_t>(drawn->count, 2);
    if (!inScene) {
        drawn->shares.resize(drawn->count);
        // A firework just as it is added takes about what any other object does.
        constexpr double usual = 600;
        std::atomic<std::size_t> bytes {0};
        constexpr std::size_t inARow = 64;
        ParallelWork(1 + static_cast<int>(std::min<std::size_t>(5, drawn->count / 1000))).forEach((drawn->count + inARow - 1) / inARow, [&](std::size_t row) {
            std::size_t found = 0;
            for (auto frame = row * inARow; frame < std::min(drawn->count, (row + 1) * inARow); ++frame) {
                double beam = 0;
                for (const auto& stroke : strokesAt(*drawn->swarm, (static_cast<double>(frame) + .5) / drawn->rate)) {
                    beam += stroke.beam;
                    // A shape for each side or tail, with what goes with it in its drawing.
                    found += stroke.shape ? 300 * stroke.points.size() : 320 + 24 * stroke.points.size();
                }
                drawn->shares[frame] = static_cast<float>(std::clamp(beam / usual, 0.0, 8.0));
            }
            bytes += found;
        });
        // About what they would all take, and as many as there is room for.
        constexpr double room = 128 << 20;
        const auto whole = static_cast<double>(bytes.load());
        const auto most = whole > room ? static_cast<double>(drawn->count) * room / whole : static_cast<double>(drawn->count);
        kept = std::clamp<std::size_t>(static_cast<std::size_t>(most), std::min<std::size_t>(drawn->count, 60), std::min(drawn->count, maximumSourceFrames));
    }
    const auto all = kept == drawn->count && !inScene;
    const auto rate = kept == drawn->count ? drawn->rate : static_cast<double>(kept - 1) / span;
    std::vector<std::shared_ptr<const PreparedDrawing>> frames;
    frames.reserve(kept);
    for (std::size_t frame = 0; frame < kept; ++frame) { frames.push_back(drawn->drawingAt((static_cast<double>(frame) + 1.0e-3) / rate)); }
    drawn->source = std::make_shared<const PreparedSource>(std::move(frames), rate);
    if (all) { drawn->swarm.reset(); }
    const juce::SpinLock::ScopedLockType lock(guard);
    std::erase_if(known, [](const auto& entry) { return entry.second.expired(); });
    known[key] = drawn;
    return drawn;
}
}
