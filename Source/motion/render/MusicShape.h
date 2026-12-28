#pragma once

#include "../model/Animation.h"
#include "../model/ClipTiming.h"
#include "../model/Digest.h"
#include "../model/GeneratorDrawing.h"
#include "../model/LiveLevels.h"
#include "../model/PreparedSource.h"
#include "../model/SoundHits.h"
#include "../model/Vec3.h"
#include "TimeCache.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <span>
#include <vector>

// Shapes made from the soundtrack: a block for each part of the sound that
// stands as high as it is loud, or a ridge for each moment of it, rolling away.
//
// Each block and each ridge is a clip of its own, and all of them draw the
// same block, or the same line, put in its place and stretched to its height
// as it plays. So an hour of music costs a few numbers for each moment of it,
// however long it is, and nothing is drawn ahead.
namespace motion::music {
// How high each pitch stands, 0 to 1, up at once and falling away.
struct Heights {
    // These and no others, for as long as the program runs.
    std::uint64_t serial = 0;
    static constexpr double rate = 120;
    static constexpr std::size_t pitches = 48;
    static constexpr double lowest = 40, highest = 9600;
    std::size_t frames = 0;
    std::vector<std::uint16_t> levels;

    // At a time of the song, `pitch` of the way from the lowest to the highest.
    double at(double time, double pitch) const {
        if (!(time >= 0) || frames < 2) { return 0; }
        const auto along = time * rate;
        if (along >= static_cast<double>(frames - 1)) { return 0; }
        const auto up = std::clamp(pitch, 0.0, 1.0) * (pitches - 1);
        const auto frame = static_cast<std::size_t>(along), low = std::min(static_cast<std::size_t>(up), pitches - 2);
        const auto later = along - static_cast<double>(frame), higher = up - static_cast<double>(low);
        const auto* here = levels.data() + frame * pitches + low;
        const auto* next = here + pitches;
        return ((here[0] * (1 - higher) + here[1] * higher) * (1 - later) + (next[0] * (1 - higher) + next[1] * higher) * later) / 65535.0;
    }
};

// `keeps`: how much of its height one still has a frame later, at each frame.
inline Heights heightsFrom(const sound::Spectrum& spectrum, const std::vector<float>& keeps, int threads) {
    constexpr auto each = static_cast<std::size_t>(sound::rate / Heights::rate);
    Heights made;
    made.frames = std::min(keeps.size(), spectrum.frames / each);
    if (made.frames < 2) { return {}; }
    made.levels.assign(made.frames * Heights::pitches, 0);
    ParallelWork(threads).forEach(Heights::pitches, [&](std::size_t pitch) {
        const auto frequency = Heights::lowest * std::pow(Heights::highest / Heights::lowest, static_cast<double>(pitch) / (Heights::pitches - 1));
        const auto place = std::clamp(sound::bandOf(frequency), 0.0, static_cast<double>(sound::bandCount - 1) - 1.0e-6);
        const auto band = static_cast<std::size_t>(place);
        const auto share = static_cast<float>(place - static_cast<double>(band));
        // A look long enough to hear low notes hears a drum coming: this much later is when it lands.
        const std::ptrdiff_t early = frequency < sound::Spectrum::lows ? 4 : frequency < sound::Spectrum::middles ? 2 : 1;
        float height = 0;
        for (std::size_t frame = 0; frame < made.frames; ++frame) {
            float loud = 0;
            for (std::size_t step = 0; step < each; ++step) {
                const auto at = static_cast<std::ptrdiff_t>(frame * each + step) - early;
                if (at >= 0) { loud = std::max(loud, spectrum.at(static_cast<std::size_t>(at), band) * (1 - share) + spectrum.at(static_cast<std::size_t>(at), band + 1) * share); }
            }
            // From 30 dB under its own loudest up to it: beside anything else's, the highs would never move.
            const auto now = loud > 25 ? std::pow(std::min(1.0f, 1 + (loud - 55) / 30), 1.6f) : 0.0f;
            height = std::max(now, height * keeps[frame]);
            made.levels[frame * Heights::pitches + pitch] = static_cast<std::uint16_t>(std::lround(height * 65535));
        }
    });
    return made;
}

// The last few worked out are kept: every edit asks again. `fall`: how long one
// takes to go most of the way down, at a clip's own time, which `clock` finds.
// With `wait` false, others of the same song when they have yet to be, if any
// are, and `exact` is false.
inline std::shared_ptr<const Heights> heightsOf(const std::shared_ptr<const sound::Spectrum>& spectrum, const Curve& fall, const PropertySpec& spec, const ClipTiming& clock, bool wait, bool* exact = nullptr) {
    if (exact != nullptr) { *exact = true; }
    if (spectrum == nullptr) { return nullptr; }
    const auto frames = spectrum->frames / static_cast<std::size_t>(sound::rate / Heights::rate);
    const auto keepsAt = [&](double time) { return static_cast<float>(std::exp(-1 / Heights::rate / std::max(.01, spec.clamp(fall.evaluate(clock.localTime(time)))))); };
    std::vector<float> keeps;
    Digest digest;
    const auto steady = fall.steady();
    if (steady) {
        digest.add(keepsAt(0));
    } else {
        for (std::size_t frame = 0; frame < frames; ++frame) {
            keeps.push_back(keepsAt(static_cast<double>(frame) / Heights::rate));
            digest.add(keeps.back());
        }
    }
    const auto key = digest.value();
    struct Made {
        std::weak_ptr<const sound::Spectrum> from;
        std::uint64_t key = 0;
        std::shared_ptr<const Heights> heights;
    };
    static juce::SpinLock guard;
    static std::vector<Made> kept;
    static std::atomic<std::uint64_t> serials {0};
    {
        const juce::SpinLock::ScopedLockType lock(guard);
        const auto found = std::find_if(kept.begin(), kept.end(), [&](const auto& made) { return made.key == key && made.from.lock() == spectrum; });
        if (found != kept.end()) {
            // The last used go last.
            std::rotate(found, found + 1, kept.end());
            return kept.back().heights;
        }
        if (!wait) {
            if (exact != nullptr) { *exact = false; }
            const auto other = std::find_if(kept.rbegin(), kept.rend(), [&](const auto& made) { return made.from.lock() == spectrum; });
            return other != kept.rend() ? other->heights : nullptr;
        }
    }
    if (steady) { keeps.assign(frames, keepsAt(0)); }
    auto heights = std::make_shared<Heights>(heightsFrom(*spectrum, keeps, std::max(1, juce::SystemStats::getNumCpus() - 2)));
    heights->serial = ++serials;
    Made released;
    const juce::SpinLock::ScopedLockType lock(guard);
    if (kept.size() >= 24) {
        released = std::move(kept.front());
        kept.erase(kept.begin());
    }
    kept.push_back({spectrum, key, heights});
    return heights;
}

// Where the one of them that is `index` along and `row` back is, at a time.
struct Place {
    bool shown = false;
    // A block's middle, on the ground, which way it is turned, and its size.
    Vec3 at;
    double turn = 0;
    Vec3 size;
    // A ridge: when it was heard, how far back it is, and how bright; and what
    // it was heard in, by its clock, when that is a sound coming in.
    double heard = 0, back = 0, gain = 1;
    const LiveHeights* coming = nullptr;
    // How tall it is beside the tallest it could be.
    double tall = 1;
    // What a row is bent round: see Bend.
    double angle = 0, radius = 0, middle = 0;
};

inline constexpr int mostBars = 192;
struct Shape {
    GeneratorKind kind = GeneratorKind::bars;
    std::span<const PropertySpec> specs;
    std::vector<Curve> parameters;
    // Song seconds to its clip's own, where its parameters are.
    ClipTiming clock;
    std::shared_ptr<const Heights> heights;
    // Heights for another Fall, until these are worked out.
    bool standsIn = false;
    // The most bars there is room to draw: with fewer than it asks for, they are
    // as far apart as that makes them, rather than some of them missing.
    int across = mostBars;

    double value(std::size_t index, double local) const { return specs[index].clamp(parameters[index].evaluate(local)); }
    // Those of sounds that are coming in, and when they are on the timeline.
    struct Coming {
        std::shared_ptr<const LiveHeights> heights;
        std::vector<std::pair<double, double>> spans;
        bool on(double time) const {
            return liveMoment().count != 0 && heights != nullptr && heights->heard() && std::any_of(spans.begin(), spans.end(), [time](const auto& span) { return time >= span.first && time < span.second; });
        }
    };
    std::vector<Coming> live;
    // One that is being heard at a time.
    const LiveHeights* comingIn(double time) const {
        const auto found = std::find_if(live.begin(), live.end(), [time](const auto& each) { return each.on(time); });
        return found != live.end() ? found->heights.get() : nullptr;
    }
    double height(double time, double pitch) const {
        auto tallest = heights != nullptr ? heights->at(time, pitch) : 0.0;
        for (const auto& each : live) {
            if (each.on(time)) { tallest = std::max(tallest, each.heights->at(time, pitch)); }
        }
        return tallest;
    }
};

// Each row is this much older than the one in front of it.
inline constexpr double rowDelay = .15;
// How often a ridge sets off, and where its line is worked out across it.
inline constexpr double ridgesPerSecond = 12;
inline constexpr int ridgePoints = 81;
// The least a block stands, so silence is flat but still there.
inline constexpr double leastHeight = .012;

// A row bent into part of a circle: a point `across` its width, `back` from its
// front, with its middle kept where the flat row's was.
struct Bend {
    double angle = 0, radius = 0, middle = 0;
    static Bend of(double width, double degrees) {
        Bend bend;
        bend.angle = degrees * std::numbers::pi / 180;
        if (std::abs(bend.angle) < 1.0e-3 || !(width > 0)) { return bend; }
        bend.radius = width / std::abs(bend.angle);
        bend.middle = bend.radius * (1 + std::cos(std::min(std::abs(bend.angle) / 2, std::numbers::pi))) / 2;
        return bend;
    }
    bool flat() const { return !(radius > 0); }
    double turnAt(double share) const { return share * angle; }
    Vec3 at(double across, double back, double width) const {
        if (flat()) { return {across, 0, -back}; }
        const auto turn = std::abs(angle) * across / width, out = radius + back;
        // Its ends come forward, or with a bend the other way, go back.
        return {out * std::sin(turn), 0, (middle - out * std::cos(turn)) * (angle > 0 ? 1 : -1)};
    }
};

inline Place placeOf(const Shape& shape, int index, int row, double time) {
    Place place;
    const auto local = shape.clock.localTime(time);
    if (shape.kind == GeneratorKind::bars) {
        namespace bar = generator_specs::bar_index;
        const auto bars = std::min(static_cast<int>(std::lround(shape.value(bar::count, local))), shape.across), rows = static_cast<int>(std::lround(shape.value(bar::rows, local)));
        if (index >= bars || row >= rows) { return place; }
        const auto width = shape.value(bar::width, local), tall = shape.value(bar::height, local), depth = shape.value(bar::depth, local);
        const auto bend = Bend::of(width, shape.value(bar::bend, local));
        const auto each = width / bars, share = (index + .5) / bars - .5;
        // Rows are as far apart as reads as a street between them.
        const auto apart = depth * 3, back = row * apart;
        place.shown = true;
        // As a ring closes, its low notes meet at the join, and its highs face them.
        const auto round = std::min(1.0, std::abs(bend.angle) / (2 * std::numbers::pi));
        const auto along = bars > 1 ? index / static_cast<double>(bars - 1) : 0.0, folded = 1 - std::abs(2 * along - 1);
        const auto pitch = along + (folded - along) * round;
        place.at = bend.at(share * width, back, width);
        // The rows about the clip's middle, unless they go all round it.
        if (bend.flat() || round < 1) { place.at.z += (rows - 1) * apart / 2 * (1 - round) * (bend.angle < 0 ? -1 : 1); }
        place.turn = -bend.turnAt(share);
        place.size = {each * (1 - shape.value(bar::gap, local) / 100), std::max(leastHeight, tall * shape.height(time - row * rowDelay, pitch)), depth};
        place.at.y = -tall / 2;
        place.tall = tall > 0 ? std::min(1.0, place.size.y / tall) : 0.0;
        return place;
    }
    namespace ridge = generator_specs::ridge_index;
    const auto lines = shape.value(ridge::count, local), depth = shape.value(ridge::depth, local);
    // Rolling on with a sound that's coming in, though the timeline be stopped.
    place.coming = shape.comingIn(time);
    const auto clock = place.coming != nullptr ? liveMoment().wall : time;
    const auto newest = std::floor(clock * ridgesPerSecond);
    const auto number = newest - row;
    const auto age = clock * ridgesPerSecond - number;
    if (age >= lines) { return place; }
    const auto width = shape.value(ridge::width, local), tall = shape.value(ridge::height, local);
    const auto bend = Bend::of(width, shape.value(ridge::bend, local));
    place.shown = true;
    place.heard = number / ridgesPerSecond;
    place.back = depth * age / lines;
    place.size = {width, tall * std::min(1.0, (age + .2) / 1.2), 0};
    place.at = {0, -tall / 2, bend.flat() ? depth / 2 : 0};
    place.gain = std::pow(std::max(0.0, 1 - age / lines), .55);
    place.angle = bend.angle;
    place.radius = bend.radius;
    place.middle = bend.middle;
    return place;
}

// One of its blocks or ridges, as a clip draws it.
class Part {
public:
    Part() = default;
    Part(std::shared_ptr<const Shape> shape, int index, int row) : shape(std::move(shape)), index(index), row(row) {}
    const Place& at(double time) const {
        return places.at(time, [&] { return placeOf(*shape, index, row, time); });
    }
    bool shows(double time) const { return at(time).shown; }
    const Shape& whole() const { return *shape; }
    // A point of the block, or line, all of them draw.
    osci::Point put(osci::Point point, double time) const {
        const auto& place = at(time);
        if (shape->kind == GeneratorKind::bars) {
            const auto x = point.x * place.size.x, z = point.z * place.size.z, c = std::cos(place.turn), s = std::sin(place.turn);
            point.x = static_cast<float>(place.at.x + x * c + z * s);
            point.y = static_cast<float>(place.at.y + point.y * place.size.y);
            point.z = static_cast<float>(place.at.z - x * s + z * c);
            return point;
        }
        // Low notes in the middle, high ones out at both sides, and nothing at its ends.
        const auto pitch = std::abs(static_cast<double>(point.x)) * 2 * 1.16;
        const auto heightBy = [&](double beside) { return place.coming != nullptr ? place.coming->atClock(place.heard, std::abs(pitch + beside)) : shape->height(place.heard, std::abs(pitch + beside)); };
        const auto up = pitch >= 1 ? 0.0 : (heightBy(-.025) + 2 * heightBy(0) + heightBy(.025)) / 4 * std::min(1.0, (1 - pitch) * 3.4);
        // Once it goes all the way round, its ends lie a little over each other, so no seam shows.
        const auto over = std::abs(place.angle) > 6.28 ? 1.003 : 1.0;
        const auto where = Bend {place.angle, place.radius, place.middle}.at(point.x * place.size.x * over, place.back, place.size.x);
        const auto shown = static_cast<float>(place.gain);
        return osci::Point(static_cast<float>(place.at.x + where.x), static_cast<float>(place.at.y + point.y * up * place.size.y), static_cast<float>(place.at.z + where.z),
            (point.r < 0 ? 1.0f : point.r) * shown, (point.g < 0 ? 1.0f : point.g) * shown, (point.b < 0 ? 1.0f : point.b) * shown);
    }

private:
    std::shared_ptr<const Shape> shape;
    int index = 0, row = 0;
    TimeCache<Place> places;
};

// The most there are of it at once: along, and back. `room`: how many in all.
inline std::array<int, 2> mostOf(const Shape& shape, int room = mostBars) {
    const auto most = [&](std::size_t index) {
        const auto& curve = shape.parameters[index];
        // Driven, it may be anything.
        if (!curve.steady() && (curve.linked() || curve.drivers != nullptr)) { return static_cast<int>(std::lround(shape.specs[index].maximum)); }
        return static_cast<int>(std::lround(std::max(1.0, shape.specs[index].clamp(curve.most()))));
    };
    if (shape.kind != GeneratorKind::bars) { return {1, std::clamp(most(generator_specs::ridge_index::count) + 1, 1, room)}; }
    const auto bars = std::min(most(generator_specs::bar_index::count), room);
    return {bars, std::clamp(most(generator_specs::bar_index::rows), 1, std::max(1, room / bars))};
}

// What every block is drawn as: 1 each way, standing on the ground.
inline std::shared_ptr<const PreparedSource> block() {
    static const auto source = [] {
        auto geometry = generator::build(*findGenerator("box"), std::array {1.0, 1.0, 1.0});
        const auto lift = [](Vec3& point) { point.y += .5; };
        for (auto& path : geometry.paths) {
            for (auto& segment : path) { std::for_each(segment.points.begin(), segment.points.end(), lift); }
        }
        std::for_each(geometry.vertices.begin(), geometry.vertices.end(), lift);
        return std::make_shared<const PreparedSource>(std::vector {generator::drawingOf(geometry)}, 1.0);
    }();
    return source;
}
// And every ridge: a line 1 long and 1 up, that hides what is behind the ground under it.
inline std::shared_ptr<const PreparedSource> ridge() {
    static const auto source = [] {
        std::vector<std::unique_ptr<osci::Shape>> shapes;
        PreparedDrawing::Mesh skirt;
        skirt.planar = true;
        const auto along = [](int point) { return static_cast<float>(point) / (ridgePoints - 1) - .5f; };
        for (int point = 0; point < ridgePoints; ++point) {
            skirt.vertices.push_back({along(point), 1, 0});
            skirt.vertices.push_back({along(point), 0, 0});
            if (point == 0) { continue; }
            shapes.push_back(std::make_unique<osci::Line>(osci::Point(along(point - 1), 1, 0), osci::Point(along(point), 1, 0)));
            const auto last = static_cast<std::uint32_t>(2 * point);
            skirt.triangles.push_back({last - 2, last - 1, last});
            skirt.triangles.push_back({last - 1, last + 1, last});
        }
        auto drawing = std::make_shared<PreparedDrawing>(std::move(shapes));
        drawing->setFaces(std::move(skirt));
        return std::make_shared<const PreparedSource>(std::vector<std::shared_ptr<const PreparedDrawing>> {std::move(drawing)}, 1.0);
    }();
    return source;
}
}
