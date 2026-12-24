#pragma once

#include "../model/Document.h"
#include <functional>
#include <limits>
#include <optional>
#include <vector>

// How a clip of lyrics changes from line to line.
namespace motion {
// Each of its pictures as a part of its own, and where one turns into the
// next or comes from, or goes to, nothing. All in the clip's own time.
struct LyricPlan {
    struct Part {
        std::size_t picture = 0;
        // Coming and going included.
        double start = 0, end = 0;
    };
    // `from` and `to` are parts.
    struct Turn {
        double start = 0, end = 0;
        std::optional<std::size_t> from, to;
    };
    std::vector<Part> parts;
    std::vector<Turn> turns;
};

// `in` and `out`: how long a line takes to come and to go, as set at a time.
inline LyricPlan planLyrics(const std::vector<LyricPicture>& pictures, LineChange change, const std::function<double(double)>& in, const std::function<double(double)>& out) {
    // Lines nearer than this turn straight into each other.
    constexpr auto near = .25;
    constexpr auto least = 1.0e-3;
    LyricPlan plan;
    const auto count = pictures.size();
    enum class Meets { no, turns, cuts };
    std::vector<Meets> before(count + 1, Meets::no);
    for (std::size_t index = 1; index < count; ++index) {
        const auto& last = pictures[index - 1];
        const auto& next = pictures[index];
        if (next.start - last.end >= near) { continue; }
        // A line that stays while another joins or leaves it isn't drawn again.
        const auto stays = std::any_of(last.lines.begin(), last.lines.end(), [&next](auto line) { return std::find(next.lines.begin(), next.lines.end(), line) != next.lines.end(); });
        before[index] = stays ? Meets::cuts : Meets::turns;
    }
    std::vector<double> coming(count, 0), going(count, 0);
    for (std::size_t index = 0; index < count; ++index) {
        const auto& picture = pictures[index];
        const auto length = picture.end - picture.start;
        if (before[index] != Meets::cuts) { coming[index] = std::max(0.0, in(picture.start)); }
        // One typed over needs no rubbing out; one turned into another goes as that comes.
        if (before[index + 1] == Meets::no) { going[index] = std::max(0.0, out(picture.start)); }
        const auto both = coming[index] + going[index];
        if (both > length) {
            coming[index] *= length / both;
            going[index] *= length / both;
        }
    }
    for (std::size_t index = 0; index < count; ++index) {
        const auto& picture = pictures[index];
        LyricPlan::Part part {index, picture.start, picture.end};
        const auto comes = coming[index] > least;
        if (comes && before[index] == Meets::turns && change != LineChange::type) {
            const auto start = pictures[index - 1].end;
            part.start = start;
            plan.parts.back().end = picture.start + coming[index];
            plan.turns.push_back({start, picture.start + coming[index], index - 1, index});
        } else if (comes) {
            plan.turns.push_back({picture.start, picture.start + coming[index], std::nullopt, index});
        }
        if (going[index] > least) { plan.turns.push_back({picture.end - going[index], picture.end, index, std::nullopt}); }
        plan.parts.push_back(part);
    }
    return plan;
}

inline BlendKind blendFor(LineChange change) {
    return change == LineChange::morph ? BlendKind::morph : change == LineChange::fade ? BlendKind::fade : BlendKind::draw;
}
}
