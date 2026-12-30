#include "../../Source/motion/model/TimeGrid.h"
#include <cassert>
#include <iostream>

namespace {
bool close(double a, double b) { return std::abs(a - b) <= 1.0e-10 * std::max({ 1.0, std::abs(a), std::abs(b) }); }
}

int main() {
    motion::TimeGrid grid;
    assert(grid.frameRate == 60);
    // These contracts are written at 30 fps.
    grid.frameRate = 30;
    const auto parses = [&](const std::string& text, double expected) {
        const auto result = grid.parsePosition(text);
        assert(result.has_value() && close(*result, expected));
    };
    const auto rejects = [&](const std::string& text) { assert(!grid.parsePosition(text).has_value()); };
    parses("0", 0); parses(" \t1.25s\r\n", 1.25); parses(".5", .5);
    parses("1e3s", 1000); parses("01:02.5", 62.5); parses("1:02:03.25", 3723.25);
    parses("90:59.999", 5459.999); parses("30 f", 1);
    parses(grid.positionLabel(12.345), 12.345); parses(grid.positionLabel(1e15), 1e15);
    for (const auto* text : {"", " ", "-1", "-0", "+1", "NaN", "inf", "1junk", "1 2", "1e", "1e+", "1e309", "1e-9999", "1e-400", "1:60", "1:60:00", "1:2:60", "1::2", ":2", "1:", "1:2:3:4", "1.5:20", "1:2e1", "1.5f", "1sf", "s", "f"}) { rejects(text); }
    // A comma is a decimal point, unless it could part thousands.
    parses("8,5", 8.5); parses("8,5 s", 8.5); parses(",5", .5); parses("0,500", .5); parses("12,34", 12.34); parses("1:02,5", 62.5); parses("1:12,250", 72.25); parses("1234,567", 1234.567);
    for (const auto* text : {"1,500", "23,976s", "1,000", "1,2,3", "1,5.2", "1.5,2", ",", "1,5f", "1,1b", "1,02:3"}) { rejects(text); }
    assert(grid.help("1,500") == "Type 1500 or 1.5" && grid.help(" 23,976 s") == "Type 23976 or 23.976" && grid.help("1,000") == "Type 1000 or 1");
    for (const auto* text : {"8,5", "0,500", "1,2,300", "1,500.2", "1,500f", "1,500b", "1:12,250", "abc", ""}) { assert(grid.help(text).empty()); }
    assert(grid.parseDuration("1,5", 2).has_value() && close(*grid.parseDuration("1,5", 2), 1.5) && !grid.parseDuration("1,500", 2).has_value());
    // b reads bars.beats whatever the ruler shows (120 BPM in 4/4 here).
    parses("5.1b", 8); parses("5b", 8); parses("2.3b", 3); parses("1.1.480b", .25);
    for (const auto* text : {"b", "0.1b", "1.5.0b", "1.1bs"}) { rejects(text); }
    assert(grid.parseDuration("1.2b", 0).has_value() && close(*grid.parseDuration("1.2b", 0), 3));
    rejects(std::string(129, '0'));
    rejects(std::string("1\0s", 3));
    parses(std::string(127, '0') + "1", 1);
    grid.display = motion::TimeDisplay::frames;
    for (const double fps : {24.0, 29.97}) {
        grid.frameRate = fps;
        parses("24", 24 / fps); parses("24f", 24 / fps);
        parses(grid.positionLabel(300 / fps), 300 / fps);
        parses("1.25s", 1.25); parses("1:02s", 62);
    }
    rejects("1.0"); rejects("1e2"); rejects("1:02"); rejects("1,5");
    parses("1,25s", 1.25);
    grid.frameRate = 0; rejects("1f"); parses("1s", 1);
    grid.frameRate = std::numeric_limits<double>::denorm_min(); rejects(std::string(128, '9') + "f"); rejects("100000f");
    grid.display = motion::TimeDisplay::beats; grid.bpm = 120; grid.beatsPerBar = 3; grid.frameRate = 24;
    parses("1.1", 0); parses("2.1.000", 1.5); parses("1.3.959", 1 + 959.0 / 1920);
    parses("2.2.480", 2.25); parses(grid.positionLabel(2.25), 2.25);
    parses(grid.label(1.5, .5), 1.5); parses("48f", 2); parses("1.25s", 1.25);
    for (const auto* text : {"1", "0.1", "1.0", "1.4", "1.1.960", "1.1.-1", "1.1.1.1", "1..1", "1.1.", "1e2.1", "1. 1"}) { rejects(text); }
    grid.bpm = 0; rejects("1.1"); parses("1s", 1);
    grid.bpm = 120; grid.beatsPerBar = 0; rejects("1.1");
    grid = motion::TimeGrid();
    grid.frameRate = 30;
    assert(close(grid.snap(0.049), 1.0 / 30));
    assert(close(grid.snap(0.051), 2.0 / 30));
    assert(close(grid.snap(-0.051), -2.0 / 30));
    assert(grid.label(1.5, 0.1) == "1.5s");
    assert(grid.positionLabel(-0.0001) == "0.000s");
    assert(grid.positionLabel(1.234) == "1.234s");
    assert(grid.tickStep(75) == 1);
    assert(grid.tickStep(30) == 5);

    grid.display = motion::TimeDisplay::frames;
    grid.frameRate = 24;
    assert(grid.positionLabel(1.5) == "36f");
    assert(grid.label(-0.5, 1) == "-12f");
    assert(close(grid.snap(0.0625), 2.0 / 24));
    assert(close(grid.snap(-0.0625), -2.0 / 24));
    assert(close(grid.tickStep(1.0e6), 1.0 / 24));
    for (double scale : { 0.1, 1.0, 30.0, 75.0, 150.0, 1000.0 }) {
        const auto step = grid.tickStep(scale);
        assert(close(step * grid.frameRate, std::round(step * grid.frameRate)));
        assert(step * scale >= 75.0 - 1.0e-9);
        assert(step * scale <= std::max(250.0, scale / grid.frameRate));
    }

    grid.display = motion::TimeDisplay::beats;
    assert(grid.snap(0.0625) == 0.125);
    assert(grid.snap(-0.0625) == -0.125);
    assert(grid.positionLabel(0) == "1.1.000");
    assert(grid.positionLabel(2) == "2.1.000");
    assert(grid.positionLabel(0.125) == "1.1.240");
    assert(grid.positionLabel(-0.5) == "0.4.000");
    assert(grid.positionLabel(-2) == "0.1.000");
    assert(grid.positionLabel(-2.5) == "-1.4.000");
    assert(grid.positionLabel(0.5 - 0.00001) == "1.2.000");
    assert(grid.label(0, 0.5) == "1.1");
    assert(grid.label(0, 0.125) == "1.1.000");
    grid.bpm = 60;
    grid.beatsPerBar = 3;
    assert(grid.positionLabel(3) == "2.1.000");
    assert(grid.positionLabel(-1) == "0.3.000");
    assert(grid.snap(0.125) == 0.25);
    assert(grid.tickStep(30) == 3);
    assert(grid.tickStep(15) == 6);
    assert(grid.tickStep(300) == 0.25);
    grid.snapping = false;
    for (auto display : { motion::TimeDisplay::seconds, motion::TimeDisplay::frames, motion::TimeDisplay::beats }) {
        grid.display = display;
        assert(grid.snap(-0.12345) == -0.12345);
    }

    grid.snapping = true;
    const auto huge = std::numeric_limits<double>::max();
    const auto tiny = std::numeric_limits<double>::denorm_min();
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    const auto inf = std::numeric_limits<double>::infinity();
    for (auto display : { motion::TimeDisplay::seconds, motion::TimeDisplay::frames, motion::TimeDisplay::beats }) {
        grid.display = display;
        for (double clock : { -1.0, 0.0, tiny, 120.0, huge, nan, inf }) {
            grid.frameRate = clock;
            grid.bpm = clock;
            grid.beatsPerBar = std::numeric_limits<int>::max();
            for (double value : { -huge, -1.0, -tiny, 0.0, tiny, 1.0, huge }) {
                assert(std::isfinite(grid.snap(value)));
                assert(!grid.label(value, tiny).empty());
                assert(!grid.positionLabel(value).empty());
                const auto step = grid.tickStep(value);
                assert(std::isfinite(step) && step > 0);
            }
        }
        assert(std::isnan(grid.snap(nan)));
        assert(grid.snap(inf) == inf);
        assert(grid.positionLabel(nan) == "\xE2\x80\x94");
    }
    grid.display = motion::TimeDisplay::beats;
    grid.bpm = -1;
    grid.beatsPerBar = 0;
    grid.snapBeats = nan;
    assert(grid.positionLabel(2) == "2.1.000");
    assert(grid.snap(0.0625) == 0.125);
    const auto ticks = [](const motion::TimeGrid& grid, double from, double to, double stride) {
        std::vector<double> result;
        grid.forEachTick(from, to, stride, [&](double time) { result.push_back(time); });
        return result;
    };
    grid = motion::TimeGrid();
    assert((ticks(grid, 0.5, 3.0, 1) == std::vector<double> {1, 2, 3}));
    assert(ticks(grid, 0, 1, 0).empty() && ticks(grid, nan, 1, 1).empty());
    assert(ticks(grid, 0, huge, tiny).size() == motion::TimeGrid::maximumTicks);
    // In beats, ticks fall on beats: at 120 then 60 BPM from beat 4, the
    // ticks one beat apart run every half second, then every second.
    grid.display = motion::TimeDisplay::beats;
    grid.tempoChanges = std::make_shared<const std::vector<motion::TempoChange>>(std::vector<motion::TempoChange> {{4, 60, false}});
    const auto beats = ticks(grid, 1.0, 3.5, 0.5);
    assert(beats.size() == 4 && close(beats[0], 1) && close(beats[1], 1.5) && close(beats[2], 2) && close(beats[3], 3));
    std::cout << "TimeGrid tests passed\n";
}
