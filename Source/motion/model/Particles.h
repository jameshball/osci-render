#pragma once

#include "ColourSpace.h"
#include "Generators.h"
#include "ParticleChoice.h"
#include "Vec3.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <numbers>
#include <optional>
#include <vector>

// Particles: many small things thrown, falling or adrift. Where each is comes
// from its age alone (thrown, slowed by the air, pulled down), so any moment
// can be drawn without the ones before it, and is the same every time. Each
// keeps the settings of the moment it was born.
namespace motion::particles {
inline constexpr double tau = 2 * std::numbers::pi;

// What someone sets. Distances are in the picture's units, which spans -1 to 1.
struct Dials {
    Way way = Way::burst;
    Look look = Look::dot;
    // How many show at once; for one coming out of another, from each.
    double many = 84;
    // How far one gets, straight up, and how wide they are thrown (degrees).
    double reaches = .65, wide = 360;
    // 0 hangs in space, 10 is a feather, 60 a spark, 100 a stone; below 0 it rises.
    double weight = 10;
    double lasts = 1.9;
    // How much of its life's path it draws behind it, in percent.
    double tail = 12;
    double size = .05;
    Vec3 area {2.1, 2.4, 1.4};
    // How empty their middle is, how much they curl, and how high they bounce, in percent.
    double hollow = 0, swirl = 0, bounce = 0;
    std::optional<double> floor;
    Hsb colour {33, 86, 100}, ends {33, 86, 100};
    bool operator==(const Dials&) const = default;
};

// The dials that are a setting each, and which; the area, the floor and the
// colours are made of several, or are more than a number.
struct DialField {
    std::size_t index;
    double Dials::*dial;
};
inline constexpr auto dialFields = [] {
    namespace at = generator_specs::particle_index;
    return std::to_array<DialField>({{at::many, &Dials::many}, {at::reaches, &Dials::reaches}, {at::wide, &Dials::wide}, {at::weight, &Dials::weight}, {at::lasts, &Dials::lasts},
        {at::tail, &Dials::tail}, {at::size, &Dials::size}, {at::hollow, &Dials::hollow}, {at::swirl, &Dials::swirl}, {at::bounce, &Dials::bounce}});
}();

// A good start for each way they can come out; smaller and fewer for one that
// comes out of another.
inline Dials startOf(Way way, bool out = false) {
    Dials dials;
    dials.way = way;
    switch (way) {
        case Way::burst: break;
        case Way::jet:
            dials.many = 160;
            dials.reaches = .9;
            dials.wide = 30;
            dials.weight = 60;
            dials.lasts = 1.6;
            dials.tail = 6;
            dials.colour = {38, 66, 100};
            break;
        case Way::fall:
            dials.many = 45;
            dials.weight = 9;
            dials.tail = 0;
            dials.size = .08;
            dials.colour = {205, 18, 100};
            break;
        case Way::drift:
            dials.many = 160;
            dials.area = {2.1, 2.1, 1};
            dials.reaches = .25;
            dials.weight = 0;
            dials.lasts = 6;
            dials.tail = 0;
            dials.colour = {42, 35, 100};
            break;
    }
    if (out) {
        dials.many = 12;
        dials.reaches = .25;
        dials.lasts = 1.1;
        dials.tail = 25;
    }
    dials.ends = dials.colour;
    return dials;
}

namespace detail {
inline double mix(double a, double b, double share) { return a + (b - a) * share; }
inline double smooth(double t) {
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3 - 2 * t);
}
template <std::size_t size>
double along(const std::array<std::array<double, 2>, size>& points, double x) {
    for (std::size_t index = 1; index < size; ++index) {
        if (x <= points[index][0]) { return mix(points[index - 1][1], points[index][1], (x - points[index - 1][0]) / (points[index][0] - points[index - 1][0])); }
    }
    return points.back()[1];
}
// Evenly spread, and always the same for the same two numbers.
inline double chance(double a, double b) {
    const auto value = std::sin(a * 127.1 + b * 311.7) * 43758.5453;
    return value - std::floor(value);
}
// How far something thrown at 1 has gone after `time`, in air that slows it by `air`.
inline double gone(double air, double time) { return (1 - std::exp(-air * time)) / air; }
}

// Weight as the two things it stands for. Light things are stopped by the
// air, heavy ones by the ground.
inline double airOf(double weight) {
    return detail::along(std::array<std::array<double, 2>, 5> {{{0, .02}, {5, 3.4}, {30, 2.9}, {70, 1.4}, {100, .3}}}, std::abs(weight));
}
inline double pullOf(double weight) {
    const auto pull = detail::along(std::array<std::array<double, 2>, 8> {{{0, 0}, {5, .4}, {10, .75}, {20, 1.15}, {30, 1.6}, {45, 2.2}, {70, 3.3}, {100, 3.8}}}, std::abs(weight));
    return weight < 0 ? -pull : pull;
}
// The speed that takes one `far` straight up before it falls or goes out.
inline double speedFor(double reaches, double weight, double life) {
    const auto air = airOf(weight), pull = std::max(0.0, pullOf(weight));
    const auto reach = [&](double speed) {
        const auto top = pull > 0 ? std::min(life, std::log(1 + air * speed / pull) / air) : life;
        return speed * detail::gone(air, top) - pull * (top - detail::gone(air, top)) / air;
    };
    double low = 0, high = 80;
    for (int step = 0; step < 40; ++step) {
        const auto middle = (low + high) / 2;
        (reach(middle) < reaches ? low : high) = middle;
    }
    return high;
}
inline double timeToFall(double drop, double weight) {
    const auto air = airOf(weight), pull = std::max(.02, pullOf(weight));
    double low = 0, high = 60;
    for (int step = 0; step < 40; ++step) {
        const auto middle = (low + high) / 2;
        (pull * (middle - detail::gone(air, middle)) / air < drop ? low : high) = middle;
    }
    return high;
}

// The dials as the maths uses them.
struct Numbers {
    double gravity = 0, air = 0, life = 2, trail = 0, fade = 60, fadeIn = 0, speed = 1, spread = 40;
    // How many at once, or how many a second.
    double burst = 0, stream = 0;
    double headStart = 0, hollow = 0, variation = 20, size = .03, endSize = -1;
    double wander = 0, wanderSpeed = .3, twinkle = 0, spin = 0, bounce = 0;
    std::optional<double> floor;
    Vec3 area;
    // Where the area is from the clip: its top, for what falls through it.
    Vec3 offset;
    Vec3 colour, ends;
    Look look = Look::dot;
    // What each gets of the beam's time.
    double beam = 1;
    // Down is the way the clip points, and the shapes lie flat.
    bool turnsDown = false, flat = false;
};

// `feeds`: another comes out of where these end, so they stay bright until then.
inline Numbers numbersFor(const Dials& dials, bool feeds = false) {
    using detail::mix;
    const auto lit = [](const Hsb& colour) {
        const auto rgb = hsbToRgb(colour);
        return Vec3 {rgb[0], rgb[1], rgb[2]};
    };
    const auto light = std::clamp(1 - std::abs(dials.weight) / 35, 0.0, 1.0), trailing = std::clamp(dials.tail / 35, 0.0, 1.0);
    const auto many = std::max(1.0e-9, dials.many);
    Numbers made;
    made.gravity = pullOf(dials.weight);
    made.air = airOf(dials.weight);
    made.life = std::max(.02, dials.lasts);
    made.trail = made.life * dials.tail / 100;
    made.fade = 60 + 40 * trailing;
    made.hollow = dials.hollow;
    made.spread = dials.wide;
    made.look = dials.look;
    made.size = dials.size;
    made.colour = lit(dials.colour);
    made.ends = lit(dials.ends);
    made.variation = std::array {10.0, 32.0, 30.0, 50.0}[static_cast<std::size_t>(dials.way)];
    made.beam = std::clamp(std::sqrt(84 / many), .6, 2.4) * (1 + dials.tail / 60);
    made.floor = dials.floor;
    made.bounce = dials.bounce;
    if (dials.way != Way::fall) { made.speed = speedFor(dials.reaches, dials.weight, made.life); }
    switch (dials.way) {
        case Way::burst: made.burst = dials.many; break;
        case Way::jet:
            made.stream = dials.many / made.life;
            made.wander = .08 * light * std::clamp((made.life - 2) / 2, 0.0, 1.0);
            break;
        case Way::fall: {
            const auto time = timeToFall(dials.area.y, dials.weight);
            made.speed = 0;
            made.spread = 0;
            made.area = {dials.area.x, 0, dials.area.z};
            made.offset = {0, dials.area.y / 2, 0};
            made.life = time * 1.6;
            made.stream = dials.many / time;
            made.headStart = time * 1.7;
            made.trail = time * dials.tail / 100;
            made.fade = 0;
            made.wander = .06 * light;
            made.wanderSpeed = .22;
            made.spin = dials.look == Look::dot ? 0 : .12;
            made.turnsDown = true;
            break;
        }
        case Way::drift:
            made.stream = dials.many / made.life;
            made.area = dials.area;
            made.headStart = made.life * 1.7;
            made.fadeIn = 30;
            made.fade = 40;
            made.wander = dials.reaches > 1 ? 0 : .09 * light;
            made.wanderSpeed = .09;
            break;
    }
    if (dials.swirl > 0) {
        made.wander = dials.swirl * .001;
        made.wanderSpeed = 4.6;
    }
    if (feeds && !dials.floor.has_value() && dials.way != Way::fall) { made.fade = 0; }
    if (dials.look == Look::glitter) {
        made.twinkle = 100;
        made.trail = 0;
        made.beam *= 4;
    } else if (dials.look == Look::ripple) {
        made.size = .01;
        made.endSize = dials.size;
        made.flat = true;
        made.speed = made.gravity = made.trail = 0;
        made.fade = 100;
        made.beam = .4;
    } else if (dials.look == Look::snowflake) {
        made.beam *= .55;
    } else if (dials.look == Look::clip) {
        made.trail = 0;
    }
    return made;
}

// Where a clip was when one was born.
struct Pose {
    Vec3 position, scale {1, 1, 1};
    // Its rotation: where X, Y and Z point.
    std::array<Vec3, 3> axes {Vec3 {1, 0, 0}, Vec3 {0, 1, 0}, Vec3 {0, 0, 1}};
    Vec3 turned(const Vec3& value) const { return axes[0] * value.x + axes[1] * value.y + axes[2] * value.z; }
};

// One of them, from where and when it was born.
struct Flight {
    double birth = 0, life = 1, id = 0;
    Vec3 from, velocity, down {0, -1, 0};
    double gravity = 0, air = 1, wander = 0, wanderSpeed = 0, size = 0;
    // How long after its birth it meets the floor, if it does.
    double lands = std::numeric_limits<double>::infinity();
    struct Hop {
        double starts = 0, gravity = 0;
        Vec3 from, velocity;
    };
    std::vector<Hop> hops;
    double settles = std::numeric_limits<double>::infinity();
    // Which numbers it has, and which way its clip was turned.
    std::size_t numbers = 0;
    std::array<Vec3, 3> axes;
    double sized = 1;

    static Vec3 fly(const Vec3& from, const Vec3& velocity, const Vec3& down, double gravity, double air, double age) {
        const auto thrown = detail::gone(air, age), fallen = gravity * (age - thrown) / air;
        return from + velocity * thrown + down * fallen;
    }
    // Without its sway, which never lands it.
    Vec3 course(double age) const { return fly(from, velocity, down, gravity, air, age); }
    Vec3 swayed(double age) const {
        auto at = course(age);
        if (!(wander > 0)) { return at; }
        const auto turn = tau * age * wanderSpeed * (.75 + .5 * detail::chance(id, 6)) + tau * detail::chance(id, 7);
        const auto reach = wander * std::min(1.0, age * 4);
        return {at.x + reach * std::cos(turn), at.y + reach * std::sin(turn), at.z + reach * std::sin(turn + 1)};
    }
    Vec3 where(double age) const {
        if (age <= lands) { return swayed(age); }
        for (auto index = hops.size(); index-- > 0;) {
            const auto& hop = hops[index];
            if (age < hop.starts) { continue; }
            // The last one settles where it comes down.
            const auto until = index + 1 < hops.size() ? hops[index + 1].starts : settles;
            return fly(hop.from, hop.velocity, down, hop.gravity, air, std::min(age, until) - hop.starts);
        }
        return swayed(lands);
    }
    static Vec3 going(const Vec3& velocity, const Vec3& down, double gravity, double air, double age) {
        const auto left = std::exp(-air * age);
        return velocity * left + down * (gravity * (1 - left) / air);
    }
};

// A drawing small enough for each of them to be drawn as: its lines, about its
// middle, the farthest of it 1 away.
struct Figure {
    std::vector<std::vector<Vec3>> lines;
    double length = 0;
};

// What throws them: its dials and its place at any of its own times (from its
// start, to `until`), and what these come out of, if anything.
struct Emitter {
    std::function<Dials(double)> dials;
    std::function<Pose(double)> pose;
    // True when neither ever changes.
    bool steady = false;
    double until = 0;
    double seed = 1;
    bool feeds = false;
    const struct Swarm* source = nullptr;
    // From the source's time to its own, and back.
    std::function<double(double)> fromSource, toSource;
    // When a burst goes off, in order, where something other than its start
    // sets it off: the music's hits.
    std::optional<std::vector<double>> bursts;
    // Which of all there are the first of those is.
    double firstBurst = 0;
    // A place on the lines they come off at one of its own times, `along` 0 to
    // 1 of the way over them, where they come off some.
    std::function<Vec3(double time, double along)> lines;
    // What each is drawn as, when that is a clip.
    std::shared_ptr<const Figure> figure;
};

// All of them there will ever be. More than there is room for go on in one of
// two ways: a steady stream comes round again (`period` seconds of it are here,
// long enough that nobody could tell), and anything else is thinned evenly.
struct Swarm {
    std::shared_ptr<const Figure> figure;
    static constexpr std::size_t most = 200000;
    double period = 0;
    std::vector<Numbers> numbers;
    // In the order they are born.
    std::vector<Flight> flights;
    // The longest any shows, its tail included.
    double longest = 0;
    bool falls = false;

    static Swarm made(const Emitter& emitter);
    // Calls `visit` with each born between two times, in order, and how much
    // later than it says it is.
    template <typename Visit>
    void eachBorn(double from, double to, Visit&& visit) const {
        const auto within = [&](double first, double last, double later) {
            const auto start = std::lower_bound(flights.begin(), flights.end(), first, [](const Flight& flight, double time) { return flight.birth < time; });
            for (auto flight = start; flight != flights.end() && flight->birth <= last; ++flight) { visit(*flight, later); }
        };
        if (!(period > 0) || flights.empty()) {
            within(from, to, 0);
            return;
        }
        const auto began = flights.front().birth;
        for (auto round = std::max(0.0, std::floor((from - began) / period)); began + round * period <= to; ++round) { within(from - round * period, to - round * period, round * period); }
    }
    // Another's too, which doesn't come round again.
    void add(const Swarm& other) {
        const auto from = numbers.size();
        numbers.insert(numbers.end(), other.numbers.begin(), other.numbers.end());
        const auto before = static_cast<std::ptrdiff_t>(flights.size());
        for (auto flight : other.flights) {
            flight.numbers += from;
            flights.push_back(std::move(flight));
        }
        std::inplace_merge(flights.begin(), flights.begin() + before, flights.end(), [](const Flight& a, const Flight& b) { return a.birth < b.birth; });
        longest = std::max(longest, other.longest);
        falls = falls || other.falls;
    }
    // As many as are born by `until`, coming round again included.
    double bornBy(double until) const {
        if (!(period > 0) || flights.empty()) { return static_cast<double>(flights.size()); }
        return static_cast<double>(flights.size()) * std::max(1.0, (until - flights.front().birth) / period);
    }
};

namespace detail {
inline void bounceOn(Flight& flight, const Numbers& numbers, double floor) {
    auto starts = flight.lands;
    auto from = flight.from, velocity = flight.velocity;
    double began = 0;
    for (int number = 1; number <= 3; ++number) {
        const auto age = starts - began;
        const auto at = Flight::fly(from, velocity, flight.down, flight.gravity, flight.air, age);
        const auto going = Flight::going(velocity, flight.down, flight.gravity, flight.air, age);
        const auto keeps = numbers.bounce / 100;
        Flight::Hop hop {starts, flight.gravity, {at.x, floor + 1.0e-4, at.z}, {going.x * (.4 + .6 * keeps), -going.y * keeps * mix(.6, 1.2, chance(flight.id, 20 + number)), going.z * (.4 + .6 * keeps)}};
        flight.hops.push_back(hop);
        flight.settles = hop.starts;
        if (hop.velocity.y < .05) { break; }
        auto low = .8 * hop.velocity.y / std::max(.05, flight.gravity), high = 2 * hop.velocity.y / std::max(.05, flight.gravity) + .02;
        for (int step = 0; step < 12; ++step) {
            const auto middle = (low + high) / 2;
            (Flight::fly(hop.from, hop.velocity, flight.down, flight.gravity, flight.air, middle).y < floor ? high : low) = middle;
        }
        starts += high;
        flight.settles = starts;
        began = hop.starts;
        from = hop.from;
        velocity = hop.velocity;
        if (starts > flight.life) { break; }
    }
}
}

inline Swarm Swarm::made(const Emitter& emitter) {
    using detail::chance;
    using detail::mix;
    Swarm swarm;
    swarm.figure = emitter.figure;
    std::optional<Dials> last;
    Pose pose;
    bool posed = false;
    // The numbers at a time, kept once for a run that is all the same.
    std::optional<double> readAt;
    const auto numbersAt = [&](double time) -> const Numbers& {
        if (!last.has_value() || (!emitter.steady && readAt != time)) {
            readAt = time;
            const auto dials = emitter.dials(time);
            if (!last.has_value() || !(*last == dials)) {
                swarm.numbers.push_back(numbersFor(dials, emitter.feeds));
                swarm.falls = dials.way == Way::fall;
                last = dials;
            }
        }
        return swarm.numbers.back();
    };
    const auto poseAt = [&](double time) -> const Pose& {
        if (!posed || !emitter.steady) { pose = emitter.pose(time); }
        posed = true;
        return pose;
    };
    // What a hit moves has only just begun to when it comes: a burst set off by
    // one is as it is a moment later.
    const auto settled = emitter.bursts.has_value() ? 1.0 / 120 : 0.0;
    // The share of them there is room for, where there will be too many.
    double room = 1;
    const auto fit = [&room](double expected) { room = expected > static_cast<double>(most) ? static_cast<double>(most) * .98 / expected : 1; };
    // The numbers at a time, only looked at.
    const auto peek = [&](double time) { return emitter.steady ? numbersAt(0) : numbersFor(emitter.dials(time), emitter.feeds); };
    // `place`: where it starts, if not in its clip's own area; `up`: the way it is thrown, if not its clip's.
    const auto launch = [&](double id, double birth, const std::optional<Vec3>& place, double share, double turn, const std::optional<Vec3>& up) {
        if (swarm.flights.size() >= most || (room < 1 && chance(id, 31) >= room)) { return; }
        const auto& numbers = numbersAt(birth + settled);
        const auto& at = poseAt(birth);
        const auto vary = numbers.variation / 100;
        const auto about = [&](double which) { return 1 + vary * (2 * chance(id, which + emitter.seed) - 1); };
        const auto scale = (at.scale.x + at.scale.y + at.scale.z) / 3;
        Flight flight;
        flight.id = id;
        flight.birth = birth;
        flight.numbers = swarm.numbers.size() - 1;
        flight.axes = at.axes;
        flight.sized = scale;
        flight.life = numbers.life * (1 + .6 * vary * (2 * chance(id, 3 + emitter.seed) - 1));
        // One of a burst with nothing in its middle goes as far as the next, so
        // a ring is round.
        const auto uneven = numbers.burst > 0 ? 1 - numbers.hollow / 100 : 1.0;
        const auto speed = numbers.speed * (1 + uneven * (about(4) - 1));
        const auto half = numbers.spread / 2 * std::numbers::pi / 180;
        const auto rise = mix(std::cos(half * numbers.hollow / 100), std::cos(half), share), out = std::sqrt(std::max(0.0, 1 - rise * rise));
        Vec3 way {out * std::cos(turn), rise, out * std::sin(turn)};
        if (up.has_value()) {
            auto ax = up->y, ay = -up->x;
            const auto length = std::hypot(ax, ay);
            if (length < 1.0e-4) {
                ax = 1;
                ay = 0;
            } else {
                ax /= length;
                ay /= length;
            }
            const Vec3 side {ay * up->z, -ax * up->z, ax * up->y - ay * up->x};
            way = {way.x * ax + way.y * up->x + way.z * side.x, way.x * ay + way.y * up->y + way.z * side.y, way.y * up->z + way.z * side.z};
            flight.velocity = way * (speed * scale);
        } else {
            flight.velocity = at.turned({way.x * at.scale.x, way.y * at.scale.y, way.z * at.scale.z}) * speed;
        }
        if (place.has_value()) {
            flight.from = *place;
        } else if (emitter.lines) {
            // Evenly over them, however many there turn out to be.
            const auto along = id * .6180339887498949 + chance(emitter.seed, 21);
            flight.from = emitter.lines(birth, along - std::floor(along)) + at.position;
        } else {
            const auto seat = [&](double which) { return chance(id, 8 + which + emitter.seed) - .5; };
            const Vec3 local {(numbers.offset.x + numbers.area.x * seat(0)) * at.scale.x, (numbers.offset.y + numbers.area.y * seat(1)) * at.scale.y, (numbers.offset.z + numbers.area.z * seat(2)) * at.scale.z};
            flight.from = at.position + at.turned(local);
        }
        flight.down = numbers.turnsDown ? at.turned({0, -1, 0}) : Vec3 {0, -1, 0};
        flight.gravity = numbers.gravity * scale;
        flight.air = std::max(1.0e-3, numbers.air);
        flight.wander = numbers.wander * scale;
        flight.wanderSpeed = numbers.wanderSpeed;
        flight.size = numbers.size * about(5);
        // What falls stops at the foot of its area.
        // Off a line, that is as far under it as its area is high.
        const auto foot = emitter.lines ? flight.from.y - 2 * numbers.offset.y * at.scale.y : at.position.y - numbers.offset.y * at.scale.y;
        const auto floor = numbers.turnsDown ? std::optional(foot) : numbers.floor;
        if (floor.has_value() && flight.course(flight.life).y < *floor) {
            double low = 0, high = flight.life;
            for (int step = 0; step < 16; ++step) {
                const auto middle = (low + high) / 2;
                (flight.course(middle).y < *floor ? high : low) = middle;
            }
            flight.lands = high;
            if (numbers.bounce > 0 && !numbers.turnsDown) { detail::bounceOn(flight, numbers, *floor); }
        }
        swarm.longest = std::max(swarm.longest, flight.life + numbers.trail);
        swarm.flights.push_back(std::move(flight));
    };
    // The way a parent was going, which is up for what comes out of it.
    const auto wayOf = [](const Flight& parent, double age) -> std::optional<Vec3> {
        const auto way = Flight::going(parent.velocity, parent.down, parent.gravity, parent.air, std::min(age, .2));
        const auto length = way.length();
        return length > 1.0e-3 ? std::optional(way * (1 / length)) : std::nullopt;
    };
    const auto setOff = emitter.bursts.has_value();
    if (emitter.source != nullptr && setOff) {
        // At each hit, out of whichever are in the air then: as many in all as
        // the dial says, not from each.
        struct Flying {
            const Flight* flight;
            double age;
        };
        std::vector<Flying> flying;
        double expected = 0;
        for (const auto birth : *emitter.bursts) { expected += std::floor(peek(birth + settled).burst + .5); }
        fit(expected);
        for (std::size_t burst = 0; burst < emitter.bursts->size(); ++burst) {
            const auto birth = (*emitter.bursts)[burst];
            const auto then = emitter.toSource != nullptr ? emitter.toSource(birth) : birth;
            flying.clear();
            emitter.source->eachBorn(then - emitter.source->longest, then, [&](const Flight& parent, double later) {
                const auto age = then - later - parent.birth;
                if (age < std::min(parent.life, parent.lands)) { flying.push_back({&parent, age}); }
            });
            if (flying.empty()) { continue; }
            const auto each = std::floor(numbersAt(birth + settled).burst + .5);
            for (double number = 1; number <= each; ++number) {
                const auto id = 5000 + number + 4099.0 * (emitter.firstBurst + static_cast<double>(burst));
                const auto& [source, age] = flying[std::min(flying.size() - 1, static_cast<std::size_t>(chance(id, 17 + emitter.seed) * static_cast<double>(flying.size())))];
                const auto& parent = *source;
                launch(id, birth, parent.where(age), (number - .5) / each, number * 2.39996 + parent.id, wayOf(parent, age));
            }
        }
        return swarm;
    }
    if (emitter.source != nullptr) {
        const auto last = emitter.toSource != nullptr ? emitter.toSource(emitter.until) : emitter.until;
        const auto ownTime = [&](double time) { return emitter.fromSource != nullptr ? emitter.fromSource(time) : time; };
        double expected = 0;
        emitter.source->eachBorn(-1.0e9, last, [&](const Flight& parent, double later) {
            const auto over = std::min(parent.life, parent.lands);
            const auto numbers = peek(std::max(0.0, ownTime(parent.birth + later + over)));
            expected += numbers.stream > 0 ? std::min(4000.0, numbers.stream * over) : std::floor(numbers.burst + .5);
        });
        fit(expected);
        emitter.source->eachBorn(-1.0e9, last, [&](const Flight& parent, double later) {
            const auto toOwn = [&](double age) { return ownTime(parent.birth + later + age); };
            const auto over = std::min(parent.life, parent.lands);
            const auto numbers = numbersAt(std::max(0.0, toOwn(over)));
            const auto up = [&](double age) { return wayOf(parent, age); };
            if (numbers.stream > 0) {
                // All along its way.
                const auto shift = chance(parent.id, 12);
                for (int number = 1; number < 4000; ++number) {
                    const auto age = (number - 1 + shift) / numbers.stream;
                    if (age > over) { break; }
                    const auto birth = toOwn(age), id = parent.id * 37 + std::floor(age * numbers.stream) + 1;
                    if (birth < 0 || birth > emitter.until) { continue; }
                    launch(id, birth, parent.where(age), chance(id, 1), number * 2.39996 + parent.id, up(age));
                }
                return;
            }
            // Where it lands, or goes out.
            const auto lands = std::isfinite(parent.lands);
            if ((emitter.source->falls || lands) && (!lands || !parent.hops.empty())) { return; }
            const auto birth = toOwn(over);
            if (birth < 0 || birth > emitter.until) { return; }
            const auto each = std::floor(numbers.burst + .5);
            for (double number = 1; number <= each; ++number) {
                const auto turn = numbers.hollow == 100 ? number / each * tau + parent.id : number * 2.39996 + parent.id;
                launch(parent.id * 37 + number, birth, parent.where(over), (number - .5) / each, turn, lands ? std::nullopt : up(over));
            }
        });
        std::stable_sort(swarm.flights.begin(), swarm.flights.end(), [](const auto& a, const auto& b) { return a.birth < b.birth; });
        return swarm;
    }
    const auto first = numbersAt(0);
    if (first.burst > 0 || setOff) {
        const auto times = setOff ? *emitter.bursts : std::vector<double> {0};
        double expected = 0;
        for (const auto time : times) { expected += std::floor(peek(time + settled).burst + .5); }
        fit(expected);
        for (std::size_t burst = 0; burst < times.size(); ++burst) {
            const auto numbers = numbersAt(times[burst] + settled);
            const auto count = std::floor(numbers.burst + .5);
            for (double number = 1; number <= count; ++number) {
                const auto id = 5000 + number + 4099.0 * (emitter.firstBurst + static_cast<double>(burst));
                auto turn = numbers.hollow == 100 ? number / numbers.burst * tau : number * 2.39996 + emitter.seed + emitter.firstBurst + static_cast<double>(burst);
                turn += .008 * numbers.variation * (chance(id, 2) - .5) * (numbers.hollow == 100 ? .3 : 1);
                launch(id, times[burst], std::nullopt, (number - .5) / numbers.burst, turn, std::nullopt);
            }
        }
        return swarm;
    }
    // One is born each time the number a second has added up to one more. The
    // first are already on their way when the clip starts.
    const auto born = [&](double id, double birth) { launch(id, birth, std::nullopt, chance(id, 1 + emitter.seed), tau * chance(id, 2 + emitter.seed), std::nullopt); };
    if (emitter.steady) {
        if (!(first.stream > 0)) { return swarm; }
        const auto expected = (emitter.until + first.headStart) * first.stream;
        // Off a drawing that may move, where each starts depends on when.
        const auto round = expected > static_cast<double>(most) && !emitter.lines;
        if (round) { swarm.period = static_cast<double>(most) / first.stream; } else { fit(expected); }
        for (double id = 1; swarm.flights.size() < most; ++id) {
            const auto birth = id / first.stream - first.headStart;
            if (birth > emitter.until) { break; }
            born(id, birth);
        }
        return swarm;
    }
    constexpr double step = 1.0 / 240, glance = .1;
    double expected = first.headStart * first.stream;
    for (double time = 0; time < emitter.until; time += glance) { expected += peek(time).stream * glance; }
    fit(expected);
    auto id = std::floor(first.headStart * first.stream);
    for (double early = 1; early <= id; ++early) { born(early, early / first.stream - first.headStart); }
    auto sum = first.headStart * first.stream, rate = first.stream;
    for (int index = 0; index * step < emitter.until && swarm.flights.size() < most; ++index) {
        const auto start = index * step;
        const auto next = numbersAt(start + step).stream;
        const auto added = (rate + next) / 2 * step;
        while (added > 0 && sum + added >= id + 1 && swarm.flights.size() < most) {
            ++id;
            born(id, start + step * std::clamp((id - sum) / added, 0.0, 1.0));
        }
        sum += added;
        rate = next;
    }
    return swarm;
}

// One line of what is drawn: its points, the colour at each, and how much of
// the beam's time it takes.
struct Stroke {
    struct Point {
        Vec3 at, colour;
    };
    std::vector<Point> points;
    double beam = 1;
    // Its last point is the thing itself, which the beam stays on.
    bool head = false;
    // One with corners to draw exactly, rather than a tail.
    bool shape = false;
    // As bright all along, however long each of its sides is.
    bool even = false;
};

namespace detail {
using Lines = std::vector<std::vector<std::array<double, 2>>>;
inline const Lines& linesOf(Look look) {
    static const Lines cross {{{-1, 0}, {1, 0}}, {{0, -1}, {0, 1}}};
    static const Lines circle = [] {
        std::vector<std::array<double, 2>> round;
        for (int step = 0; step <= 14; ++step) { round.push_back({std::cos(step / 14.0 * tau), std::sin(step / 14.0 * tau)}); }
        return Lines {round};
    }();
    static const Lines snowflake = [] {
        std::vector<std::array<double, 2>> arms {{0, 0}};
        for (int arm = 0; arm < 6; ++arm) {
            const auto c = std::cos(arm * std::numbers::pi / 3), s = std::sin(arm * std::numbers::pi / 3);
            for (const auto& [x, y] : std::array<std::array<double, 2>, 7> {{{.55, 0}, {.85, .3}, {.55, 0}, {.85, -.3}, {.55, 0}, {1, 0}, {0, 0}}}) { arms.push_back({x * c - y * s, x * s + y * c}); }
        }
        return Lines {arms};
    }();
    return look == Look::glitter ? cross : look == Look::snowflake ? snowflake : circle;
}

inline void draw(const Flight& flight, const Numbers& numbers, double now, const Figure* figure, std::vector<Stroke>& strokes) {
    const auto age = now - flight.birth, trail = numbers.trail;
    if (age < 0 || age >= flight.life) { return; }
    const auto stop = flight.hops.empty() ? flight.lands : std::numeric_limits<double>::infinity();
    if (age >= stop + trail) { return; }
    const auto burnt = age / flight.life;
    auto bright = numbers.fade > 0 ? std::pow(std::min(1.0, (1 - burnt) / (numbers.fade / 100)), .8) : 1.0;
    if (numbers.fadeIn > 0) { bright *= std::min(1.0, burnt / (numbers.fadeIn / 100)); }
    if (numbers.twinkle > 0) {
        const auto phase = std::fmod(age * (7 + 6 * chance(flight.id, 11)) + 9 * chance(flight.id, 12), 1);
        bright *= mix(1, phase < .3 ? 1 - phase / .3 : 0, numbers.twinkle / 100);
    }
    if (bright < .02) { return; }
    // The tail is further through its life than the head.
    const auto colour = [&](double along, double value) {
        const auto turned = smooth((burnt + (1 - along) * .5 * std::min(1.0, trail) - .4) / .4);
        return (numbers.colour + (numbers.ends - numbers.colour) * turned) * value;
    };
    const auto here = flight.where(std::min(age, stop));
    if (numbers.look != Look::dot && age < stop) {
        const auto size = (numbers.endSize >= 0 ? mix(flight.size, numbers.endSize, 1 - (1 - burnt) * (1 - burnt)) : flight.size) * flight.sized;
        const auto spin = numbers.spin > 0 ? numbers.spin * age * tau * (chance(flight.id, 13) - .5) * 2 + tau * chance(flight.id, 14) : 0.0;
        const auto c = std::cos(spin), s = std::sin(spin), lean = 80 * std::numbers::pi / 180;
        const auto shown = colour(1, bright);
        if (numbers.look == Look::clip) {
            if (figure == nullptr) { return; }
            // No more of the beam than the finest of the others.
            const auto each = numbers.beam * std::min(2.2, 40 / std::max(1.0e-6, figure->length));
            for (const auto& line : figure->lines) {
                Stroke stroke;
                stroke.shape = stroke.even = true;
                double length = 0;
                for (std::size_t index = 0; index < line.size(); ++index) {
                    const auto& at = line[index];
                    if (index > 0) { length += (at - line[index - 1]).length(); }
                    stroke.points.push_back({here + flight.axes[0] * ((at.x * c - at.y * s) * size) + flight.axes[1] * ((at.x * s + at.y * c) * size) + flight.axes[2] * (at.z * size), shown});
                }
                stroke.beam = each * length;
                strokes.push_back(std::move(stroke));
            }
            return;
        }
        for (const auto& line : linesOf(numbers.look)) {
            Stroke stroke;
            stroke.shape = true;
            stroke.beam = numbers.beam * static_cast<double>(line.size() - 1);
            for (const auto& [x, y] : line) {
                const Vec3 local {(x * c - y * s) * size, (x * s + y * c) * size, 0};
                // A ripple lies on the ground, whichever way its clip is turned.
                const auto at = numbers.flat ? Vec3 {local.x, local.y * std::cos(lean), local.y * std::sin(lean)} : flight.axes[0] * local.x + flight.axes[1] * local.y;
                stroke.points.push_back({here + at, shown});
            }
            strokes.push_back(std::move(stroke));
        }
    }
    if (trail <= 0) {
        if (numbers.look == Look::dot) { strokes.push_back({{{here, colour(1, bright)}}, 4 * numbers.beam, true, false}); }
        return;
    }
    const auto from = std::max(0.0, age - trail), to = std::min(age, stop);
    if (from >= to) { return; }
    const auto steps = static_cast<int>(std::clamp(std::ceil((to - from) * (flight.gravity != 0 ? 9 : 3) + (numbers.wander > 0 ? numbers.wanderSpeed * trail * 7 : 0) + (flight.hops.empty() ? 0 : 4)), 2.0, 24.0));
    Stroke stroke;
    stroke.points.reserve(static_cast<std::size_t>(steps) + 1);
    for (int step = 0; step <= steps; ++step) {
        const auto along = step / static_cast<double>(steps);
        stroke.points.push_back({flight.where(mix(from, to, std::pow(along, 1.15))), colour(along, bright * mix(.1 + .8 * std::pow(along, 1.4), 1, std::pow(along, 6)))});
    }
    stroke.head = numbers.look == Look::dot && age < stop;
    stroke.beam = numbers.beam * (std::min(1.0, 6.0 / steps) * steps + (stroke.head ? 3.2 : 0));
    strokes.push_back(std::move(stroke));
}
}

// Everything that shows at one of the clip's own times.
inline std::vector<Stroke> strokesAt(const Swarm& swarm, double now) {
    std::vector<Stroke> strokes;
    swarm.eachBorn(now - swarm.longest, now, [&](const Flight& flight, double later) { detail::draw(flight, swarm.numbers[flight.numbers], now - later, swarm.figure.get(), strokes); });
    return strokes;
}
}
