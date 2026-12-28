#pragma once

#include "../model/Vec3.h"
#include "../../../modules/osci_render_core/shape/osci_Point.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <numbers>
#include <optional>
#include <vector>

namespace motion {
// A point's place alone, as osci::Point keeps it.
struct PlainPoint {
    float x = 0, y = 0, z = 0;
    bool finite() const { return std::isfinite(x) && std::isfinite(y) && std::isfinite(z); }
};
}

// Jelly: an object that's flattened as it lands, stretches as it flies, leans
// as it sets off and stops, and winds as it turns. All of it is worked out
// from how the object moved up to a moment, with nothing carried from one
// frame to the next, so frames drawn in any order are the same.
namespace motion::jelly {
// Three columns: where a space's axes go in the one outside it.
struct Matrix {
    std::array<Vec3, 3> columns {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    Vec3 operator*(Vec3 point) const { return columns[0] * point.x + columns[1] * point.y + columns[2] * point.z; }
    Matrix operator*(const Matrix& inner) const { return {{*this * inner.columns[0], *this * inner.columns[1], *this * inner.columns[2]}}; }
    std::optional<Matrix> inverse() const {
        const auto across = columns[1].cross(columns[2]), up = columns[2].cross(columns[0]), along = columns[0].cross(columns[1]);
        const auto volume = columns[0].dot(across);
        if (!std::isfinite(volume) || std::abs(volume) < 1.0e-12) { return std::nullopt; }
        const auto a = across / volume, b = up / volume, c = along / volume;
        return Matrix {{{{a.x, b.x, c.x}, {a.y, b.y, c.y}, {a.z, b.z, c.z}}}};
    }
    // Turned about `turn`, by as many radians as it is long.
    static Matrix turned(Vec3 turn) {
        const auto angle = turn.length();
        if (!(angle > 1.0e-12)) { return {}; }
        const auto axis = turn / angle;
        const auto about = [&](Vec3 point) { return point * std::cos(angle) + axis.cross(point) * std::sin(angle) + axis * (axis.dot(point) * (1 - std::cos(angle))); };
        return {{about({1, 0, 0}), about({0, 1, 0}), about({0, 0, 1})}};
    }
};

// Where an object is: its anchor, in its own space, lands on `at`, and what is
// round it goes through `axes`.
struct Place {
    Matrix axes;
    Vec3 at, anchor;
    // This, inside a place further out.
    Place within(const Place& outer) const { return {outer.axes * axes, outer.axes * (at - outer.anchor) + outer.at, anchor}; }
};

// How much room an object takes up in its own space.
struct Extent {
    Vec3 low {1, 1, 1}, high {-1, -1, -1};
    bool empty() const { return high.x < low.x; }
    void include(Vec3 point) {
        if (!point.finite()) { return; }
        if (empty()) {
            low = high = point;
            return;
        }
        low = {std::min(low.x, point.x), std::min(low.y, point.y), std::min(low.z, point.z)};
        high = {std::max(high.x, point.x), std::max(high.y, point.y), std::max(high.z, point.z)};
    }
    double height() const { return high.y - low.y; }
};

// Its foot to its top, a layer at a time.
inline constexpr std::size_t layerCount = 11;

inline double eased(double amount) {
    amount = std::clamp(amount, 0.0, 1.0);
    return amount * amount * (3 - 2 * amount);
}

// What Jelly makes of an object at one moment. Applied to its points in its
// own space, or for an effect on what holds it (`outside`), just after.
struct Shape {
    bool active = false, outside = false;
    double foot = 0, top = 0, middleX = 0, middleZ = 0, widest = 1;
    std::array<double, layerCount> tall {}, height {}, fat {};
    std::array<Matrix, layerCount> turn;
    std::array<Vec3, layerCount> lean;
    Vec3 anchor, drop;
    Place own;
    Matrix undo;

    osci::Point apply(osci::Point input) const {
        const auto at = place({input.x, input.y, input.z});
        return osci::Point(at.x, at.y, at.z).withColour(input.r, input.g, input.b);
    }
    PlainPoint place(PlainPoint input) const {
        if (!active) { return input; }
        Vec3 point {input.x, input.y, input.z};
        if (outside) { point = undo * (point - own.at) + own.anchor; }
        const auto whole = top - foot;
        const auto level = std::clamp(point.y, foot, top);
        const auto up = (level - foot) / whole;
        const auto place = up * (layerCount - 1);
        const auto layer = std::min(static_cast<std::size_t>(place), layerCount - 2);
        const auto share = place - static_cast<double>(layer);
        const auto between = [&](const auto& values) { return values[layer] * (1 - share) + values[layer + 1] * share; };
        const auto wider = between(fat) - 1;
        const auto spread = [&](double away) { return away + widest * std::tanh(away * wider / widest); };
        const auto from = Vec3 {middleX + spread(point.x - middleX), foot + whole * between(height) + point.y - level, middleZ + spread(point.z - middleZ)} - anchor;
        point = (turn[layer] * from) * (1 - share) + (turn[layer + 1] * from) * share + anchor + drop + between(lean) * std::pow(up, 1.4);
        if (outside) { point = own.axes * (point - own.anchor) + own.at; }
        if (!point.finite()) { return input; }
        return {static_cast<float>(point.x), static_cast<float>(point.y), static_cast<float>(point.z)};
    }
};

// How an object moved, from when it first shows to when it's last seen: read
// at the same moments whatever frames are drawn, so nothing shimmers.
class Body {
public:
    using Placed = std::function<Place(double time)>;
    // `placed`: where it is at a time; `owned`: where it is in what holds it.
    Body(Placed placed, Placed owned, Extent room, double start, double end) : place(std::move(placed)), own(std::move(owned)), extent(room), first(start) {
        const auto length = std::max(0.0, end - start);
        if (extent.empty() || !(extent.height() > 1.0e-6) || !std::isfinite(length)) { return; }
        rate = std::min(240.0, most / std::max(length, 1.0));
        const auto count = static_cast<std::size_t>(std::ceil(length * rate)) + 4;
        moments.reserve(count);
        Matrix before;
        Vec3 turned;
        for (std::size_t index = 0; index < count; ++index) {
            // Just after, so a key that jumps there has.
            const auto now = place(at(index) + 1.0e-7);
            const auto facing = facingOf(now.axes, before);
            if (index > 0) { turned = turned + between(before, facing); }
            before = facing;
            moments.push_back({now.at, {}, turned, facing, now.axes.columns[1].length() * extent.height()});
        }
        for (std::size_t index = 0; index + 1 < count; ++index) { moments[index].speed = (moments[index + 1].at - moments[index].at) * rate; }
        moments.back().speed = moments[count - 2].speed;
        findLandings();
        moving = std::any_of(moments.begin(), moments.end(), [this](const Moment& moment) { return !(moment.at == moments.front().at) || !(moment.turned == moments.front().turned); });
    }

    // Whether it ever goes anywhere or turns: what doesn't never wobbles.
    bool moves() const { return moving; }

    // Its shape at a time: how far it wobbles past (0 to .9), and the seconds
    // until it's still. `outside`: for an effect on what holds it.
    // Everything it's made of asks for the same one in turn, so the last is
    // kept. A prepared composition, and so this, is one thread's at a time.
    const Shape& shapeAt(double time, double strength, double wobble, double settle, bool outside) const {
        const std::array<double, 5> asked {time, strength, wobble, settle, outside ? 1.0 : 0.0};
        auto& last = kept[outside ? 1 : 0];
        if (!last.has_value() || last->first != asked) { last.emplace(asked, shapeMade(time, strength, wobble, settle, outside)); }
        return last->second;
    }

private:
    Shape shapeMade(double time, double strength, double wobble, double settle, bool outside) const {
        Shape shape;
        if (moments.size() < 4 || !std::isfinite(time) || !(strength > 0)) { return shape; }
        const auto now = place(time);
        const auto undone = now.axes.inverse();
        const auto up = now.axes.columns[1].normalized(1.0e-9);
        if (!undone.has_value() || !up.has_value()) { return shape; }
        shape.outside = outside;
        if (outside) {
            shape.own = own(time);
            const auto back = shape.own.axes.inverse();
            if (!back.has_value()) { return shape; }
            shape.undo = *back;
        }
        const auto here = momentAt(time);
        const auto& moment = moments[here];
        const auto tall = std::max(1.0e-6, now.axes.columns[1].length() * extent.height());
        const auto fade = 4.6 / settle;
        const auto swings = fade * std::numbers::pi / std::log(1 / std::max(wobble, .05));
        const Spring spring {fade, swings, .66 / swings};
        const auto lasts = 1.6 * settle;

        // The last time it landed, if it has.
        double since = 9;
        const Landing* landed = nullptr;
        for (const auto& landing : landings) {
            if (landing.time > time) { break; }
            if (landing.falling) {
                since = time - landing.time;
                landed = &landing;
            }
        }
        // Taller the faster it flies, once it has left the ground.
        const auto stretch = std::min(.3, .028 * std::abs(moment.speed.dot(*up)) / tall) * eased((since - 3.3 / swings) * swings / 1.65);
        const auto late = 2.3 / swings;
        const auto turnNow = moment.turned + between(moment.facing, facingOf(now.axes, moment.facing));
        for (std::size_t layer = 0; layer < layerCount; ++layer) {
            const auto height = static_cast<double>(layer) / (layerCount - 1);
            // Each layer a moment after the one below.
            const auto when = time - 1.32 / swings * height;
            double squash = 0;
            for (const auto& landing : landings) {
                if (landing.time >= when) { break; }
                if (when < landing.time + 1.5 * lasts) { squash -= hardness(landing, swings) * spring.left(when - landing.time); }
            }
            shape.tall[layer] = 1 + strength * (std::clamp(squash, -.76, .62) + stretch);
            shape.fat[layer] = std::pow(shape.tall[layer], -.45);
            shape.height[layer] = layer == 0 ? 0 : shape.height[layer - 1] + (shape.tall[layer] + shape.tall[layer - 1]) / 2 / (layerCount - 1);
            const auto wound = held(turnedAt(time - late * height) - turnNow, mostTurn) * strength;
            shape.turn[layer] = *undone * (Matrix::turned(wound) * now.axes);
            auto thrown = thrownAt(time - .3 * late * height, spring, lasts);
            thrown = thrown - *up * up->dot(thrown);
            shape.lean[layer] = *undone * held(thrown * -strength, .8 * tall);
        }
        // Its foot waits where it landed while it's flat, then catches up.
        if (landed != nullptr) {
            const auto waits = 1 - eased((since * swings - 1.2) / 6.5);
            const auto risen = std::max(0.0, (now.at - landed->at).dot(*up));
            shape.drop = *undone * (*up * (-risen * waits * std::min(1.0, hardness(*landed, swings) / .3) * strength));
        }
        shape.foot = extent.low.y;
        shape.top = extent.high.y;
        shape.middleX = (extent.low.x + extent.high.x) / 2;
        shape.middleZ = (extent.low.z + extent.high.z) / 2;
        // Something long spreads less than something tall, or its ends fly off.
        const auto half = std::max({1.0e-6, (extent.high.x - extent.low.x) / 2, (extent.high.z - extent.low.z) / 2});
        const auto slender = extent.height() / half;
        shape.widest = .9 * extent.height() * std::min(1.0, slender * slender);
        shape.anchor = now.anchor;
        shape.active = true;
        return shape;
    }

    mutable std::array<std::optional<std::pair<std::array<double, 5>, Shape>>, 2> kept;
    static constexpr double most = 1 << 17, mostTurn = 70 * std::numbers::pi / 180;
    struct Moment {
        Vec3 at, speed;
        // Every turn it has made, added up, so any number of them counts.
        Vec3 turned;
        Matrix facing;
        double tall = 0;
    };
    struct Landing {
        double time = 0, lost = 0, moved = 0, tall = 1;
        bool falling = true;
        Vec3 at;
    };
    // Spring's own way of settling, there within a tenth of a swing.
    struct Spring {
        double fade, swings, rise;
        double left(double since) const { return since <= 0 ? 0 : std::min(1.0, since / rise) * std::exp(-fade * since) * std::cos(swings * std::max(0.0, since - rise)); }
    };

    double at(std::size_t index) const { return first + static_cast<double>(index) / rate; }
    std::size_t momentAt(double time) const { return static_cast<std::size_t>(std::clamp(std::floor((time - first) * rate + 1.0e-6), 0.0, static_cast<double>(moments.size() - 1))); }

    // Its axes, each a unit long; one of no size keeps the way it last faced.
    static Matrix facingOf(const Matrix& axes, const Matrix& before) {
        auto facing = before;
        for (std::size_t axis = 0; axis < 3; ++axis) { facing.columns[axis] = axes.columns[axis].normalized(1.0e-9).value_or(before.columns[axis]); }
        return facing;
    }
    // The turn that takes one way of facing to another.
    static Vec3 between(const Matrix& from, const Matrix& to) {
        Vec3 axis;
        double along = 0;
        for (std::size_t column = 0; column < 3; ++column) {
            axis = axis + from.columns[column].cross(to.columns[column]);
            along += from.columns[column].dot(to.columns[column]);
        }
        const auto sine = axis.length() / 2, cosine = (along - 1) / 2;
        return sine > 1.0e-12 ? axis * (std::atan2(sine, cosine) / (2 * sine)) : Vec3 {};
    }
    // No longer than `limit`, coming up to it gently.
    static Vec3 held(Vec3 value, double limit) {
        const auto length = value.length();
        return length > 1.0e-12 ? value * (limit * std::tanh(length / limit) / length) : Vec3 {};
    }
    Vec3 turnedAt(double time) const {
        const auto place = std::clamp((time - first) * rate, 0.0, static_cast<double>(moments.size() - 1));
        const auto index = std::min(static_cast<std::size_t>(place), moments.size() - 2);
        const auto share = place - static_cast<double>(index);
        return moments[index].turned * (1 - share) + moments[index + 1].turned * share;
    }
    // A landing is where its speed up and down stops or turns at once. It can
    // fall between two moments, or on one, so two before are held against two after.
    void findLandings() {
        for (std::size_t index = 2; index + 2 < moments.size();) {
            const auto& moment = moments[index];
            const auto up = moment.facing.columns[1];
            const auto speed = [&](std::size_t which) { return moments[which].speed.dot(up); };
            const auto before = speed(index - 1), after = speed(index + 1);
            const auto lost = before * after < 0 ? std::abs(before) : std::max(0.0, std::abs(before) - std::abs(after));
            const auto tall = std::max(1.0e-6, moment.tall);
            if (lost < .4 * tall || std::abs(before - after) < std::abs(speed(index) - speed(index + 2))) {
                ++index;
                continue;
            }
            auto lowest = moment.at.dot(up), highest = lowest;
            for (auto back = index - std::min<std::size_t>(index, 23); back < index; ++back) {
                lowest = std::min(lowest, moments[back].at.dot(up));
                highest = std::max(highest, moments[back].at.dot(up));
            }
            const auto on = std::abs(speed(index) - before) > .5 * std::abs(after - before);
            landings.push_back({at(index) + (on ? 0 : 1 / rate), lost, highest - lowest, tall, before < 0, moment.at});
            index += 3;
        }
    }
    // How hard a landing is: by how fast it was going, though a soft one still
    // shows; and stopping on the way up stretches it a little.
    static double hardness(const Landing& landing, double swings) {
        const auto lost = landing.lost / landing.tall;
        const auto hard = std::min({.8, 1.2 * std::pow(lost / swings, .36), 6 * landing.moved / landing.tall}) * eased((lost - .4) / .4);
        return landing.falling ? hard : -.4 * hard;
    }
    // How far its changes of speed up to a time have thrown its top.
    Vec3 thrownAt(double time, const Spring& spring, double lasts) const {
        Vec3 thrown;
        if (time < first) { return thrown; }
        const auto newest = momentAt(time);
        const auto count = std::min(newest, static_cast<std::size_t>(lasts * rate));
        const auto start = time - at(newest);
        const auto step = 1 / rate;
        // A turn at a time, rather than a sine for each.
        auto fades = std::exp(-spring.fade * start);
        auto cosine = std::cos(spring.swings * (start - spring.rise)), sine = std::sin(spring.swings * (start - spring.rise));
        const auto fadeStep = std::exp(-spring.fade * step), cosineStep = std::cos(spring.swings * step), sineStep = std::sin(spring.swings * step);
        auto since = start;
        for (std::size_t back = 0; back < count; ++back) {
            const auto index = newest - back;
            const auto left = since < spring.rise ? std::max(0.0, since / spring.rise) * fades : fades * cosine;
            thrown = thrown + (moments[index].speed - moments[index - 1].speed) * left;
            since += step;
            fades *= fadeStep;
            const auto turned = cosine * cosineStep - sine * sineStep;
            sine = sine * cosineStep + cosine * sineStep;
            cosine = turned;
        }
        return thrown / spring.swings;
    }

    Placed place, own;
    Extent extent;
    double first = 0, rate = 240;
    std::vector<Moment> moments;
    std::vector<Landing> landings;
    bool moving = false;
};
}
