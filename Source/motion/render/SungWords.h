#pragma once

#include "../model/PreparedSource.h"
#include "../model/TimedText.h"
#include <algorithm>
#include <map>
#include <memory>
#include <vector>

// Lines of lyrics whose words light up as they are sung.
namespace motion {
namespace detail {
// A letter's shape, as bright as `level` beside what it is.
class DimmedShape final : public osci::Shape {
public:
    DimmedShape(std::shared_ptr<const PreparedDrawing> whole, std::size_t index, float level) : whole(std::move(whole)), index(index), level(level) { len = shape()->length(); }
    osci::Point nextVector(float progress) override {
        auto point = shape()->nextVector(progress);
        if (level >= 1) { return point; }
        // White, where it has no colour of its own.
        point.r = (point.r < 0 ? 1.0f : point.r) * level;
        point.g = (point.g < 0 ? 1.0f : point.g) * level;
        point.b = (point.b < 0 ? 1.0f : point.b) * level;
        return point;
    }
    void scale(float, float, float) override {}
    void translate(float, float, float) override {}
    float length() override { return len; }
    std::unique_ptr<osci::Shape> clone() override { return std::make_unique<DimmedShape>(whole, index, level); }
    std::string type() override { return shape()->type(); }

private:
    osci::Shape* shape() const { return whole->shape(index); }
    std::shared_ptr<const PreparedDrawing> whole;
    std::size_t index;
    float level;
};
}

// The letter a point is on, or the one nearest it.
inline std::size_t letterAt(const std::vector<juce::Rectangle<float>>& letters, const osci::Point& point) {
    std::size_t nearest = 0;
    auto least = std::numeric_limits<float>::infinity();
    for (std::size_t index = 0; index < letters.size(); ++index) {
        const auto& box = letters[index];
        const auto outside = std::hypot(std::max({box.getX() - point.x, 0.0f, point.x - box.getRight()}), std::max({box.getY() - point.y, 0.0f, point.y - box.getBottom()}));
        // Inside two, the one it is more in the middle of.
        const auto away = outside * 1000 + std::abs(point.x - box.getCentreX());
        if (away < least) {
            least = away;
            nearest = index;
        }
    }
    return nearest;
}

// `picture` with a frame for each time more of it is sung, at the lyrics' own
// times: what isn't yet is `level` (0 to 1) as bright. All of it is drawn all
// along, so what is sung doesn't dim as the rest joins it. On a display that
// can't dim (`xyOnly`), what isn't sung yet is left out.
inline std::shared_ptr<const PreparedSource> sungSource(const LyricPicture& picture, float level, bool xyOnly) {
    const auto whole = picture.source != nullptr ? picture.source->sharedDrawingAt(0) : nullptr;
    if (whole == nullptr || picture.sung == nullptr || picture.letters == nullptr || picture.sung->size() != picture.letters->size() || picture.sung->empty() || level >= 1) { return picture.source; }
    // The same words are asked for at every edit: kept for as long as
    // something is drawn from them.
    struct Made {
        std::weak_ptr<const std::vector<double>> sung;
        std::weak_ptr<const PreparedSource> source;
        float level = 1;
        bool xyOnly = false;
    };
    static juce::SpinLock guard;
    static std::map<const void*, Made> kept;
    const void* const key = picture.sung.get();
    {
        const juce::SpinLock::ScopedLockType lock(guard);
        const auto found = kept.find(key);
        if (found != kept.end() && found->second.level == level && found->second.xyOnly == xyOnly && found->second.sung.lock() == picture.sung) {
            auto source = found->second.source.lock();
            if (source != nullptr) { return source; }
        }
    }
    // Sung within a thousandth of a second is sung together.
    constexpr auto together = 1.0e-3;
    std::vector<double> times;
    for (const auto time : *picture.sung) {
        if (time > picture.start + together && time < picture.end - together) { times.push_back(time); }
    }
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end(), [](double a, double b) { return b - a < together; }), times.end());
    // Each run of joined shapes is on one letter.
    std::vector<double> sungAt(whole->shapeCount(), 0);
    std::optional<osci::Point> last;
    for (std::size_t index = 0; index < whole->shapeCount(); ++index) {
        const auto start = whole->shape(index)->nextVector(0);
        const auto joined = last.has_value() && std::hypot(start.x - last->x, start.y - last->y) < 1.0e-5f;
        sungAt[index] = joined ? sungAt[index - 1] : (*picture.sung)[letterAt(*picture.letters, start)];
        last = whole->shape(index)->nextVector(1);
    }
    std::vector<std::shared_ptr<const PreparedDrawing>> frames;
    for (std::size_t frame = 0; frame <= times.size(); ++frame) {
        const auto now = (frame == 0 ? picture.start : times[frame - 1]) + together;
        std::vector<std::unique_ptr<osci::Shape>> shapes;
        shapes.reserve(whole->shapeCount());
        for (std::size_t index = 0; index < whole->shapeCount(); ++index) {
            const auto sung = sungAt[index] <= now;
            if (!sung && xyOnly) { continue; }
            shapes.push_back(std::make_unique<detail::DimmedShape>(whole, index, sung ? 1.0f : level));
        }
        auto drawing = std::make_shared<PreparedDrawing>(std::move(shapes));
        drawing->setFaces(whole->faces());
        frames.push_back(std::move(drawing));
    }
    times.push_back(86400.0);
    const auto timing = FrameTiming::createFromEndSeconds(std::move(times));
    if (!timing) { return picture.source; }
    auto source = std::make_shared<const PreparedSource>(std::move(frames), timing.timing);
    const juce::SpinLock::ScopedLockType lock(guard);
    if (kept.size() >= 4096) { std::erase_if(kept, [](const auto& entry) { return entry.second.source.expired(); }); }
    kept[key] = {picture.sung, source, level, xyOnly};
    return source;
}
}
