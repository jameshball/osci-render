#include "SceneBuilder.h"

#include "MeshAnimation.h"
#include "MeshSimplifier.h"
#include "SceneKeys.h"
#include "SourceDecoding.h"
#include "../model/ColourSpace.h"
#include "../../../modules/osci_file_import/third_party/chinese_postman/ParallelWork.h"

namespace motion::scene3d {
namespace {
// How the parts of a frame are measured: one is a pixel of a 1080 picture.
constexpr double pixel = 2.0 / 1080;
// The most triangles kept of any one mesh: more than a beam can show.
constexpr std::size_t mostTriangles = 60000;

template <typename Item>
const Item& atFrame(const std::vector<Item>& items, int frame) { return items[items.size() == 1 ? 0 : static_cast<std::size_t>(frame)]; }

class Builder {
public:
    Builder(const Scene& scene, BuiltScene& built, const std::atomic<bool>* cancel, std::atomic<double>* progress)
        : scene(scene), built(built), cancel(cancel), progress(progress), work(std::max(1, juce::SystemStats::getNumPhysicalCpus())) {}

    juce::Result run() {
        if (!sound()) { return juce::Result::fail("This 3D scene is damaged: something in it is impossibly far away or large. Export it again."); }
        built.frameRate = scene.frameRate;
        built.still = scene.frames == 1;
        built.duration = built.still ? Clip().duration : scene.frames / scene.frameRate;
        const auto fixed = built.frame;
        const auto sampled = sample();
        if (sampled.failed()) { return sampled; }
        if (!frameScene(fixed)) { return juce::Result::fail("There is nothing to draw in this 3D scene: no meshes or curves that show."); }
        leaveOutCutters();
        std::vector<std::optional<BuiltObject>> made(scene.objects.size());
        std::vector<juce::Result> results(scene.objects.size(), juce::Result::ok());
        tooLarge.assign(scene.objects.size(), 0);
        reached.assign(scene.objects.size(), 0);
        work.forEach(scene.objects.size(), [&](std::size_t index) {
            if (!samples[index].out && !cancelled()) { results[index] = buildObject(index, made[index]); }
            advance(index, 1);
        }, true);
        if (cancelled()) { return juce::Result::fail("Import cancelled."); }
        for (const auto& result : results) {
            if (result.failed()) { return result; }
        }
        std::size_t total = 0;
        for (std::size_t index = 0; index < made.size(); ++index) {
            if (tooLarge[index] != 0) { built.tooLarge.add(scene.objects[index].name); }
            if (!made[index].has_value()) { continue; }
            total += made[index]->asset->data.getSize();
            built.objects.push_back(std::move(*made[index]));
        }
        // A project much larger couldn't be opened again.
        constexpr std::size_t mostInAll = std::size_t {1} << 30;
        if (total > mostInAll) { return juce::Result::fail("This 3D scene is too detailed to keep in a project, over 1 GB. Simplify its meshes or export fewer frames."); }
        nameApart(built.objects, [](BuiltObject& object) -> SceneObjectLink& { return object.asset->sceneObject; });
        built.limited = scene.limited;
        if (built.objects.empty() && !built.tooLarge.isEmpty()) { return juce::Result::fail("\"" + built.tooLarge[0] + "\" is too detailed to keep in a project. Simplify it or export fewer frames."); }
        if (built.objects.empty()) { return juce::Result::fail("There is nothing to draw in this 3D scene: no meshes or curves that show."); }
        buildCameras();
        nameApart(built.cameras, [](BuiltCamera& camera) -> SceneObjectLink& { return camera.link; });
        return juce::Result::ok();
    }

private:
    // Each given a name of its own to be known by when the file is read again:
    // a file may use one for several, which are told apart by their order.
    template <typename Item, typename LinkOf>
    static void nameApart(std::vector<Item>& items, LinkOf&& linkOf) {
        std::set<std::string> all, used;
        for (auto& item : items) { all.insert(linkOf(item).name); }
        for (auto& item : items) {
            auto& link = linkOf(item);
            if (used.insert(link.name).second) { continue; }
            const auto name = link.name;
            for (int number = 2; all.contains(link.name) || !used.insert(link.name).second; ++number) { link.name = name + " " + std::to_string(number); }
        }
    }
    // Whether every place is one that can be worked with: a damaged file may
    // have numbers that are too much for the sums done with them.
    bool sound() const {
        const auto usable = [](const std::vector<Place>& places) {
            return std::all_of(places.begin(), places.end(), [](const Place& place) { return std::all_of(place.m.begin(), place.m.end(), [](double value) { return std::abs(value) < 1.0e12; }); });
        };
        return std::all_of(scene.objects.begin(), scene.objects.end(), [&](const auto& object) { return usable(object.places); })
            && std::all_of(scene.cameras.begin(), scene.cameras.end(), [&](const auto& camera) {
                return usable(camera.places) && std::all_of(camera.width.begin(), camera.width.end(), [](double value) { return std::abs(value) < 1.0e12; });
            });
    }
    // How far an object has come, 0 to 1, told as how far they all have: each
    // counts for its meshes, as one that changes takes longer than all the
    // rest together.
    void advance(std::size_t index, double share) {
        if (progress == nullptr) { return; }
        const juce::SpinLock::ScopedLockType guard(reaching);
        reached[index] = std::max(reached[index], share);
        double done = 0, all = 0;
        for (std::size_t object = 0; object < reached.size(); ++object) {
            const auto weight = static_cast<double>(std::max<std::size_t>(scene.objects[object].meshCount, 1));
            done += weight * reached[object];
            all += weight;
        }
        progress->store(done / all, std::memory_order_relaxed);
    }
    bool cancelled() const { return cancel != nullptr && cancel->load(std::memory_order_relaxed); }

    // What is known of an object from a few frames of it.
    struct Sampled {
        // Some of its points in the scene, frame by frame of those sampled.
        std::vector<std::vector<Vec3>> points;
        // The least any of it is from a camera, as half the picture's width
        // there; how finely it is seen.
        double closest = std::numeric_limits<double>::infinity();
        bool shows = false, out = false;
    };

    juce::Result sample() {
        const auto count = std::min(scene.frames, 24);
        for (int index = 0; index < count; ++index) { frames.push_back(count > 1 ? static_cast<int>(static_cast<std::int64_t>(index) * (scene.frames - 1) / (count - 1)) : 0); }
        samples.resize(scene.objects.size());
        std::vector<juce::Result> results(scene.objects.size(), juce::Result::ok());
        work.forEach(scene.objects.size(), [&](std::size_t index) {
            const auto& object = scene.objects[index];
            auto& sampled = samples[index];
            sampled.points.resize(frames.size());
            Mesh mesh;
            int loaded = -1;
            for (std::size_t frame = 0; frame < frames.size(); ++frame) {
                const auto shown = atFrame(object.shown, frames[frame]);
                if (shown < 0) { continue; }
                if (cancelled()) { return; }
                if (shown != loaded) {
                    results[index] = object.mesh(static_cast<std::size_t>(shown), mesh);
                    if (results[index].failed()) { return; }
                    loaded = shown;
                }
                const auto& place = atFrame(object.places, frames[frame]);
                const auto step = std::max<std::size_t>(1, mesh.points.size() / 400);
                for (std::size_t point = 0; point < mesh.points.size(); point += step) {
                    const auto at = moved(place, meshanimation::at(mesh.points[point]));
                    if (at.finite()) { sampled.points[frame].push_back(at); }
                }
                sampled.shows = sampled.shows || !sampled.points[frame].empty();
            }
        }, true);
        if (cancelled()) { return juce::Result::fail("Import cancelled."); }
        for (const auto& result : results) {
            if (result.failed()) { return result; }
        }
        return juce::Result::ok();
    }

    // The scene's middle and how much smaller it is made, so it sits in the
    // space osci-motion's own objects do, whatever units it was made in. A few
    // far-flung points don't count.
    bool frameScene(const std::optional<SceneFrame>& fixed) {
        std::array<std::vector<double>, 3> along;
        for (const auto& sampled : samples) {
            for (const auto& points : sampled.points) {
                for (const auto& point : points) {
                    for (std::size_t axis = 0; axis < 3; ++axis) { along[axis].push_back(point[axis]); }
                }
            }
        }
        if (along[0].empty()) { return false; }
        const auto middle = [&along](std::size_t axis) {
            auto values = along[axis];
            std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2), values.end());
            return values[values.size() / 2];
        };
        giveDepth({middle(0), middle(1), middle(2)});
        Vec3 least, most;
        const auto between = [](std::vector<double>& values, double share) {
            const auto index = static_cast<std::ptrdiff_t>(share * static_cast<double>(values.size() - 1));
            std::nth_element(values.begin(), values.begin() + index, values.end());
            return values[static_cast<std::size_t>(index)];
        };
        least = {between(along[0], .01), between(along[1], .01), between(along[2], .01)};
        most = {between(along[0], .99), between(along[1], .99), between(along[2], .99)};
        centre = (least + most) * .5;
        const auto size = (most - least).length();
        unit = size > 0 && std::isfinite(size) ? 2 / size : 1;
        // A scene brought in again is placed as it was the first time.
        if (fixed.has_value()) {
            centre = {fixed->x, fixed->y, fixed->z};
            unit = fixed->unit;
        }
        built.frame = SceneFrame {centre.x, centre.y, centre.z, unit};
        for (std::size_t index = 0; index < samples.size(); ++index) { samples[index].closest = closestTo(samples[index].points); }
        return true;
    }
    // osci-motion's cameras all have perspective. One without looks all but
    // the same from far off through a narrow lens, as wide as it was where the
    // scene is; not so far that depths run together.
    void giveDepth(Vec3 middle) {
        cameras = scene.cameras;
        constexpr double narrow = 4;
        for (auto& camera : cameras) {
            if (std::none_of(camera.fieldOfView.begin(), camera.fieldOfView.end(), [](double fov) { return !(fov > 0); })) { continue; }
            const auto count = std::max(camera.places.size(), camera.fieldOfView.size());
            std::vector<Place> places;
            std::vector<double> lens;
            for (std::size_t frame = 0; frame < count; ++frame) {
                auto place = atFrame(camera.places, static_cast<int>(frame));
                const auto fov = atFrame(camera.fieldOfView, static_cast<int>(frame));
                if (!(fov > 0)) {
                    const auto back = column(place, 2).normalized(1.0e-300).value_or(Vec3 {0, 0, 1});
                    const auto from = column(place, 3);
                    const auto away = atFrame(camera.width, static_cast<int>(frame)) / 2 / std::tan(narrow * std::numbers::pi / 360) + (middle - from).dot(back);
                    place.m[3] += back.x * away;
                    place.m[7] += back.y * away;
                    place.m[11] += back.z * away;
                }
                places.push_back(place);
                lens.push_back(fov > 0 ? fov : narrow);
            }
            camera.places = std::move(places);
            camera.fieldOfView = std::move(lens);
        }
    }
    Vec3 placed(Vec3 point) const { return (point - centre) * unit; }
    // Seen by a camera of its own, or else by one looking at all of it.
    double closestTo(const std::vector<std::vector<Vec3>>& points) const {
        auto closest = std::numeric_limits<double>::infinity();
        for (const auto& camera : cameras) {
            for (std::size_t frame = 0; frame < frames.size(); ++frame) {
                const auto& place = atFrame(camera.places, frames[frame]);
                const auto from = column(place, 3), back = column(place, 2).normalized(1.0e-300).value_or(Vec3 {0, 0, 1});
                const auto half = std::tan(std::clamp(atFrame(camera.fieldOfView, frames[frame]), 1.0, 179.0) * std::numbers::pi / 360);
                for (const auto& point : points[frame]) {
                    const auto ahead = -(point - from).dot(back);
                    const auto aside = (point - from + back * ahead).length();
                    if (ahead > 0 && aside < ahead * half * 1.5) { closest = std::min(closest, ahead * half * unit); }
                }
            }
        }
        return std::isfinite(closest) ? std::clamp(closest, .05, 1.5) : 1.0;
    }

    // Some scenes are cut, frame by frame, to a box their camera carries, for
    // programs that can't leave out what is out of view. The box is no part of
    // the picture: it goes where the camera goes, and holds all but the whole
    // scene.
    void leaveOutCutters() {
        for (std::size_t index = 0; index < scene.objects.size(); ++index) {
            const auto& object = scene.objects[index];
            if (!samples[index].shows) { samples[index].out = true; }
            if (object.meshCount != 1 || object.places.size() < 2) { continue; }
            for (const auto& camera : cameras) {
                if (camera.places.size() < 2 || !carried(object, camera) || !holdsScene(index)) { continue; }
                samples[index].out = true;
                built.leftOut.add(object.name);
                keptWithin[static_cast<std::size_t>(&camera - cameras.data())] = viewOf(object, camera);
                break;
            }
        }
    }
    // Degrees across the widest picture that shows nothing of where the box
    // cut the scene: just inside the narrowest of it, seen from its camera.
    double viewOf(const Object& object, const Camera& camera) const {
        Mesh mesh;
        if (object.mesh(0, mesh).failed()) { return 180; }
        const auto& eye = camera.places.front();
        auto narrowest = std::numeric_limits<double>::infinity();
        for (const auto& point : mesh.points) {
            const auto from = moved(object.places.front(), meshanimation::at(point)) - column(eye, 3);
            const auto ahead = -from.dot(column(eye, 2));
            if (ahead > 0) { narrowest = std::min(narrowest, std::max(std::abs(from.dot(column(eye, 0))), std::abs(from.dot(column(eye, 1)))) / ahead); }
        }
        return std::isfinite(narrowest) ? 2 * std::atan(narrowest * .85) * 180 / std::numbers::pi : 180;
    }
    bool carried(const Object& object, const Camera& camera) const {
        const auto seenFrom = [&](int frame, Vec3 point) {
            const auto& eye = atFrame(camera.places, frame);
            const auto from = point - column(eye, 3);
            return Vec3 {from.dot(column(eye, 0)), from.dot(column(eye, 1)), from.dot(column(eye, 2))};
        };
        const auto size = 2 / unit;
        bool moves = false;
        for (const auto frame : frames) {
            const auto& now = atFrame(object.places, frame);
            const auto& first = atFrame(object.places, frames.front());
            for (const auto& corner : {Vec3 {}, Vec3 {1, 0, 0}, Vec3 {0, 1, 0}}) {
                if ((seenFrom(frame, moved(now, corner)) - seenFrom(frames.front(), moved(first, corner))).length() > size * 1.0e-3) { return false; }
            }
            moves = moves || (column(atFrame(camera.places, frame), 3) - column(atFrame(camera.places, frames.front()), 3)).length() > size * 1.0e-2;
        }
        return moves;
    }
    bool holdsScene(std::size_t box) const {
        std::size_t inside = 0, all = 0;
        for (std::size_t frame = 0; frame < frames.size(); ++frame) {
            const auto& place = atFrame(scene.objects[box].places, frames[frame]);
            Vec3 least {1.0e300, 1.0e300, 1.0e300}, most {-1.0e300, -1.0e300, -1.0e300};
            const std::array<Vec3, 3> axes {column(place, 0), column(place, 1), column(place, 2)};
            const auto own = [&](Vec3 point) {
                const auto from = point - column(place, 3);
                return Vec3 {from.dot(axes[0]) / std::max(axes[0].dot(axes[0]), 1.0e-300), from.dot(axes[1]) / std::max(axes[1].dot(axes[1]), 1.0e-300), from.dot(axes[2]) / std::max(axes[2].dot(axes[2]), 1.0e-300)};
            };
            for (const auto& point : samples[box].points[frame]) {
                const auto at = own(point);
                least = {std::min(least.x, at.x), std::min(least.y, at.y), std::min(least.z, at.z)};
                most = {std::max(most.x, at.x), std::max(most.y, at.y), std::max(most.z, at.z)};
            }
            const auto slack = (most - least).length() * .02;
            for (std::size_t other = 0; other < samples.size(); ++other) {
                if (other == box) { continue; }
                for (const auto& point : samples[other].points[frame]) {
                    const auto at = own(point);
                    ++all;
                    inside += at.x > least.x - slack && at.y > least.y - slack && at.z > least.z - slack && at.x < most.x + slack && at.y < most.y + slack && at.z < most.z + slack ? 1u : 0u;
                }
            }
        }
        return all > 0 && inside * 10 >= all * 8;
    }

    juce::Result buildObject(std::size_t index, std::optional<BuiltObject>& result) {
        const auto& object = scene.objects[index];
        // The frames it shows from and to.
        int first = 0, last = scene.frames - 1;
        while (first < scene.frames && atFrame(object.shown, first) < 0) { ++first; }
        while (last >= 0 && atFrame(object.shown, last) < 0) { --last; }
        if (first > last) { return juce::Result::ok(); }

        // Where it is on each frame, as turns and scales, unless it is ever
        // skewed: then its meshes are placed in the scene themselves.
        const auto still = object.places.size() == 1;
        std::vector<Pose> poses;
        // Shrunk to nothing it has no turn: that of when it last was, or will
        // next be, something. One that never is draws nothing.
        auto there = still ? std::size_t {0} : static_cast<std::size_t>(first);
        const auto gone = [](const Place& place) { return std::max({column(place, 0).length(), column(place, 1).length(), column(place, 2).length()}) * 1.0e9 < 1; };
        while (there < object.places.size() && gone(object.places[there])) { ++there; }
        if (there == object.places.size()) { return juce::Result::ok(); }
        for (int frame = 0; frame < (still ? 1 : scene.frames); ++frame) {
            const auto& place = atFrame(object.places, frame);
            const auto nothing = gone(place);
            auto pose = nothing && !poses.empty() ? std::optional(poses.back()) : poseOf(nothing ? object.places[there] : place);
            if (!pose.has_value()) {
                poses.clear();
                break;
            }
            if (nothing) {
                pose->position = column(place, 3);
                pose->scale = {};
            }
            poses.push_back(*pose);
        }
        const auto skewed = poses.empty();

        // Its meshes, each once; placed in the scene, each once a frame.
        std::vector<int> shown;
        for (int frame = 0; frame < scene.frames; ++frame) { shown.push_back(atFrame(object.shown, frame)); }
        std::vector<std::pair<int, int>> wanted; // mesh, frame placed at
        if (skewed && !still) {
            for (int frame = 0; frame < scene.frames; ++frame) {
                if (shown[static_cast<std::size_t>(frame)] < 0) { continue; }
                wanted.emplace_back(shown[static_cast<std::size_t>(frame)], frame);
                shown[static_cast<std::size_t>(frame)] = static_cast<int>(wanted.size()) - 1;
            }
        } else {
            std::map<int, int> known;
            for (auto& mesh : shown) {
                if (mesh < 0) { continue; }
                const auto [at, isNew] = known.try_emplace(mesh, static_cast<int>(wanted.size()));
                if (isNew) { wanted.emplace_back(mesh, 0); }
                mesh = at->second;
            }
        }
        // As it is when it first shows is as it was made: turned 0 and scaled
        // 1, whichever way up and in whatever units its file has it. Unless it
        // stretches as it goes, which only its own axes say.
        const auto rest = skewed ? Pose {} : poses[there];
        const auto stretches = std::any_of(poses.begin(), poses.end(), [&](const Pose& pose) {
            const Vec3 by {pose.scale.x / rest.scale.x, pose.scale.y / rest.scale.y, pose.scale.z / rest.scale.z};
            return std::abs(by.x - by.y) > 1.0e-4 * std::abs(by.x) || std::abs(by.y - by.z) > 1.0e-4 * std::abs(by.y);
        });
        const auto upright = stretches ? Quaternion {} : rest.rotation;
        const Vec3 size = rest.scale * unit;
        const auto mirrored = !skewed && size.x * size.y * size.z < 0;
        const auto read = [&](std::size_t index, Mesh& mesh) {
            const auto result = object.mesh(static_cast<std::size_t>(wanted[index].first), mesh);
            if (result.failed()) { return result; }
            const auto inside = [&](const auto& corners) { return std::all_of(corners.begin(), corners.end(), [&](std::uint32_t corner) { return corner < mesh.points.size(); }); };
            if (!std::all_of(mesh.points.begin(), mesh.points.end(), [](const auto& point) { return meshanimation::at(point).finite(); })
                || !std::all_of(mesh.triangles.begin(), mesh.triangles.end(), inside) || !std::all_of(mesh.lines.begin(), mesh.lines.end(), inside)) {
                return juce::Result::fail("The object \"" + object.name + "\" in this 3D scene is damaged. Export it again.");
            }
            const auto& place = atFrame(object.places, wanted[index].second);
            for (auto& point : mesh.points) {
                const auto local = meshanimation::at(point);
                const auto at = skewed ? placed(moved(place, local)) : upright.rotate(local.x * size.x, local.y * size.y, local.z * size.z);
                point = {static_cast<float>(at.x), static_cast<float>(at.y), static_cast<float>(at.z)};
            }
            // A mirrored surface keeps its outside out.
            if (mirrored) {
                for (auto& triangle : mesh.triangles) { std::swap(triangle[1], triangle[2]); }
            }
            return result;
        };
        auto rough = false;
        {
            Mesh middle;
            const auto had = read(wanted.size() / 2, middle);
            if (had.failed()) { return had; }
            rough = meshanimation::isRough(middle);
        }
        meshanimation::Animation animation;
        animation.frameRate = scene.frameRate;
        const auto gathered = gather(animation, wanted.size(), read, samples[index].closest, rough, [&](double share) { advance(index, share * gathering); });
        if (gathered.failed()) { return gathered; }
        // A mesh nothing is left of (all at one point) shows nothing.
        std::vector<int> kept(animation.meshes.size(), -1);
        std::size_t count = 0;
        for (std::size_t mesh = 0; mesh < animation.meshes.size(); ++mesh) {
            if (animation.meshes[mesh].empty()) { continue; }
            const auto follows = animation.same[mesh] && mesh > 0 && kept[mesh - 1] >= 0;
            kept[mesh] = static_cast<int>(count);
            if (count != mesh) { animation.meshes[count] = std::move(animation.meshes[mesh]); }
            animation.same[count++] = follows;
        }
        animation.meshes.resize(count);
        animation.same.resize(count);
        for (auto& mesh : shown) { mesh = mesh < 0 ? -1 : kept[static_cast<std::size_t>(mesh)]; }
        while (first <= last && shown[static_cast<std::size_t>(first)] < 0) { ++first; }
        while (last >= first && shown[static_cast<std::size_t>(last)] < 0) { --last; }
        if (first > last) { return juce::Result::ok(); }

        // What never moves turns about its own middle, wherever the file has
        // its origin: often the middle of the scene, a poor thing to turn it by.
        Vec3 pivot;
        if (still) {
            Vec3 least {1.0e300, 1.0e300, 1.0e300}, most {-1.0e300, -1.0e300, -1.0e300};
            for (const auto& point : animation.meshes[static_cast<std::size_t>(shown[static_cast<std::size_t>(first)])].points) {
                least = {std::min<double>(least.x, point[0]), std::min<double>(least.y, point[1]), std::min<double>(least.z, point[2])};
                most = {std::max<double>(most.x, point[0]), std::max<double>(most.y, point[1]), std::max<double>(most.z, point[2])};
            }
            if (least.x <= most.x) { pivot = (least + most) * .5; }
            for (auto& mesh : animation.meshes) {
                for (auto& point : mesh.points) { point = {static_cast<float>(point[0] - pivot.x), static_cast<float>(point[1] - pivot.y), static_cast<float>(point[2] - pivot.z)}; }
            }
        }
        const auto changes = animation.meshes.size() > 1 || std::any_of(shown.begin() + first, shown.begin() + last + 1, [](int mesh) { return mesh < 0; });
        animation.frames = changes ? shown : std::vector<int> {0};

        BuiltObject made;
        made.start = first / scene.frameRate;
        made.duration = (last - first + 1) / scene.frameRate;
        made.properties = look(object, animation, rough);
        double reach = 0;
        for (const auto& point : animation.meshes[static_cast<std::size_t>(shown[static_cast<std::size_t>(first)])].points) { reach = std::max(reach, meshanimation::at(point).length()); }
        if (!skewed) {
            for (auto& pose : poses) {
                pose.rotation = pose.rotation * Quaternion {upright.w, -upright.x, -upright.y, -upright.z};
                pose.scale = {pose.scale.x / rest.scale.x, pose.scale.y / rest.scale.y, pose.scale.z / rest.scale.z};
            }
            place(poses, pivot, reach, samples[index].closest, first, last, made.properties);
        }
        if (skewed && still) { made.properties["position.x"].base = pivot.x; made.properties["position.y"].base = pivot.y; made.properties["position.z"].base = pivot.z; }

        auto asset = std::make_shared<Asset>();
        asset->name = object.name.isNotEmpty() ? object.name : "Object";
        asset->sceneObject = {asset->name.toStdString(), motionOf(made.properties, objectMotion), made.start, made.duration};
        asset->extension = meshanimation::extension;
        asset->data = meshanimation::write(animation, [&](double share) { advance(index, gathering + share * writing); });
        advance(index, gathering + writing);
        animation = {};
        const auto decoded = asset->data.getSize() > maximumSourceBytes ? juce::Result::fail("Too large.") : decodeAsset(*asset, cancel);
        if (cancelled()) { return juce::Result::fail("Import cancelled."); }
        // It was just made, so it is only ever too large to be.
        if (decoded.failed()) {
            tooLarge[index] = 1;
            return juce::Result::ok();
        }
        made.asset = std::move(asset);
        result = std::move(made);
        return juce::Result::ok();
    }

    // An object's meshes, welded and made as simple as they can be without it
    // showing, a surface that only moves kept one surface. Read a few at a
    // time, and each surface made simple once it is whole: as they come, a
    // long simulation would not fit in memory.
    template <typename Read>
    juce::Result gather(meshanimation::Animation& animation, std::size_t count, Read&& read, double closest, bool rough, const std::function<void(double)>& said) {
        // Its surfaces: a mesh, and those after it that are the same moved,
        // which keep only their points.
        std::vector<Poses> surfaces;
        const auto finish = [&](std::size_t whole) {
            work.forEach(whole, [&](std::size_t index) {
                if (cancelled()) { return; }
                auto& poses = surfaces[index];
                weld(poses);
                if (rough) {
                    for (auto& pose : poses) {
                        if (&pose != &poses.front()) { pose.triangles = poses.front().triangles; }
                        smooth(pose, 2);
                    }
                }
                simplify(poses, closest * pixel * .75, mostTriangles);
            }, whole > 1);
            for (std::size_t index = 0; index < whole; ++index) {
                for (auto& pose : surfaces[index]) {
                    animation.same.push_back(&pose != &surfaces[index].front());
                    animation.meshes.push_back(std::move(pose));
                }
            }
            surfaces.erase(surfaces.begin(), surfaces.begin() + static_cast<std::ptrdiff_t>(whole));
        };
        constexpr std::size_t atOnce = 16;
        for (std::size_t from = 0; from < count; from += atOnce) {
            std::vector<Mesh> meshes(std::min(atOnce, count - from));
            std::vector<juce::Result> results(meshes.size(), juce::Result::ok());
            work.forEach(meshes.size(), [&](std::size_t mesh) {
                if (!cancelled()) { results[mesh] = read(from + mesh, meshes[mesh]); }
            }, meshes.size() > 1);
            for (const auto& result : results) {
                if (result.failed()) { return result; }
            }
            for (auto& mesh : meshes) {
                const auto* surface = surfaces.empty() ? nullptr : &surfaces.back().front();
                if (surface != nullptr && surface->points.size() == mesh.points.size() && surface->triangles == mesh.triangles && surface->lines == mesh.lines) {
                    mesh.triangles = {};
                    mesh.lines = {};
                    surfaces.back().push_back(std::move(mesh));
                } else {
                    surfaces.emplace_back().push_back(std::move(mesh));
                }
            }
            if (surfaces.size() > 1) { finish(surfaces.size() - 1); }
            said(static_cast<double>(from + meshes.size()) / static_cast<double>(count));
            if (cancelled()) { return juce::Result::fail("Import cancelled."); }
        }
        finish(surfaces.size());
        return cancelled() ? juce::Result::fail("Import cancelled.") : juce::Result::ok();
    }

    // How it is drawn to start with: clean lines, in its material's colour.
    static PropertyMap look(const Object& object, const meshanimation::Animation& animation, bool rough) {
        auto properties = defaultProperties(objectPropertySpecs);
        const auto& mesh = animation.meshes[animation.meshes.size() / 2];
        if (!mesh.triangles.empty()) {
            properties["outline"].base = 100;
            properties["simplify"].base = 40;
            // Its outline alone is all there is to draw of it.
            if (rough) { properties["edges"].base = 0; }
        }
        const auto screen = [](float linear) { return linear <= .0031308f ? std::max(0.0f, linear) * 12.92f : 1.055f * std::pow(std::min(1.0f, linear), 1 / 2.4f) - .055f; };
        const auto colour = rgbToHsb({screen(object.colour[0]), screen(object.colour[1]), screen(object.colour[2])});
        // Greys are drawn white: how bright a line is says how it is lit.
        if (colour.saturation > 15) {
            properties["colour.hue"].base = colour.hue;
            properties["colour.saturation"].base = colour.saturation;
        }
        return properties;
    }

    // Three properties' keys, one for each axis.
    void key(PropertyMap& properties, const std::array<const char*, 3>& names, const Keys& keys, const std::vector<Vec3>& values) const {
        for (std::size_t axis = 0; axis < names.size(); ++axis) {
            if (names[axis] == nullptr) { continue; }
            auto& curve = properties[names[axis]];
            const auto at = [&](int frame) { return values[static_cast<std::size_t>(frame)][axis]; };
            curve.base = at(keys.frames.front());
            // An axis nothing happens along needs none of the others' keys...
            // but keys a point has together are moved together.
            for (std::size_t index = 0; index < keys.frames.size() && keys.frames.size() > 1; ++index) {
                Keyframe made {keys.frames[index] / scene.frameRate, at(keys.frames[index]), Interpolation::cubic};
                if (index > 0) { made.incomingSlope = keys.between[index - 1].arrives[axis] * scene.frameRate; }
                if (index < keys.between.size()) { made.outgoingSlope = keys.between[index].leaves[axis] * scene.frameRate; }
                if (index == 0) { made.incomingSlope = made.outgoingSlope; }
                if (index == keys.between.size()) { made.outgoingSlope = made.incomingSlope; }
                curve.setKey(made);
            }
        }
    }

    // Keys that move it as it moved, to within half a pixel where it is seen
    // closest.
    void place(const std::vector<Pose>& poses, Vec3 pivot, double reach, double closest, int first, int last, PropertyMap& properties) const {
        const auto allowed = closest * pixel * .5;
        const auto frameCount = static_cast<int>(poses.size());
        std::vector<Vec3> positions, scales;
        std::vector<Quaternion> turns;
        for (const auto& pose : poses) {
            positions.push_back(placed(pose.position) + pose.rotation.rotate(pivot.x * pose.scale.x, pivot.y * pose.scale.y, pivot.z * pose.scale.z));
            scales.push_back(pose.scale);
            turns.push_back(pose.rotation);
        }
        std::vector<Vec3> angles;
        for (const auto& turn : turns) { angles.push_back(eulerOf(turn, angles.empty() ? Vec3 {} : angles.back())); }
        const auto from = frameCount > 1 ? first : 0, to = frameCount > 1 ? last : 0;
        const auto item = [](const auto& items, int frame) -> const auto& { return items[static_cast<std::size_t>(frame)]; };
        key(properties, {"position.x", "position.y", "position.z"}, keysOf(positions, from, to, [&](Vec3 value, int frame) { return (value - item(positions, frame)).length() / allowed; }), positions);
        key(properties, {"rotation.x", "rotation.y", "rotation.z"}, keysOf(angles, from, to, [&](Vec3 value, int frame) { return apart(value, item(turns, frame)) * std::max(reach, 1.0e-6) / allowed; }), angles);
        key(properties, {"scale.x", "scale.y", "scale.z"}, keysOf(scales, from, to, [&](Vec3 value, int frame) { return (value - item(scales, frame)).length() * std::max(reach, 1.0e-6) / allowed; }), scales);
    }
    // How far a turn by angles is from another, in radians.
    static double apart(Vec3 angles, const Quaternion& turn) { return 2 * std::acos(std::clamp(std::abs(Quaternion::fromEulerDegrees(angles.x, angles.y, angles.z).dot(turn)), 0.0, 1.0)); }

    void buildCameras() {
        for (const auto& camera : cameras) {
            BuiltCamera made;
            made.name = camera.name.isNotEmpty() ? camera.name.toStdString() : "Camera";
            made.properties = defaultProperties(cameraPropertySpecs);
            std::vector<Vec3> positions, angles;
            std::vector<Quaternion> turns;
            for (const auto& place : camera.places) {
                positions.push_back(placed(column(place, 3)));
                const auto back = column(place, 2).normalized(1.0e-300).value_or(Vec3 {0, 0, 1});
                const auto right = column(place, 1).cross(back).normalized(1.0e-300).value_or(Vec3 {1, 0, 0});
                turns.push_back(quaternionOf({right, back.cross(right), back}));
                angles.push_back(eulerOf(turns.back(), angles.empty() ? Vec3 {} : angles.back()));
            }
            const auto half = std::tan(std::clamp(camera.fieldOfView.front(), 1.0, 179.0) * std::numbers::pi / 360);
            // As far off as the nearest thing it sees shows by a third of a
            // pixel; a camera turns by its angles, so they are what is blended.
            auto nearest = std::numeric_limits<double>::infinity();
            for (const auto& sampled : samples) {
                if (!sampled.out) { nearest = std::min(nearest, sampled.closest); }
            }
            const auto allowed = nearest * pixel / 3;
            const auto item = [](const auto& items, int frame) -> const auto& { return items[static_cast<std::size_t>(frame)]; };
            const auto last = static_cast<int>(camera.places.size()) - 1;
            key(made.properties, {"position.x", "position.y", "position.z"}, keysOf(positions, 0, last, [&](Vec3 value, int frame) { return (value - item(positions, frame)).length() / allowed; }), positions);
            key(made.properties, {"rotation.x", "rotation.y", "rotation.z"}, keysOf(angles, 0, last, [&](Vec3 value, int frame) { return apart(value, item(turns, frame)) / (half * pixel / 3); }), angles);
            const auto within = keptWithin.find(static_cast<std::size_t>(&camera - cameras.data()));
            std::vector<Vec3> lens;
            for (const auto fov : camera.fieldOfView) { lens.push_back({std::clamp(within != keptWithin.end() ? std::min(fov, within->second) : fov, 1.0, 179.0), 0, 0}); }
            key(made.properties, {"fov", nullptr, nullptr}, keysOf(lens, 0, static_cast<int>(lens.size()) - 1, [&](Vec3 value, int frame) { return std::abs(value.x - item(lens, frame).x) / .02; }), lens);
            made.link = {made.name, motionOf(made.properties, cameraMotion)};
            built.cameras.push_back(std::move(made));
        }
        const auto cut = [&](int from, int to, int camera) {
            if (camera >= 0 && to > from) { built.cuts.push_back({from / scene.frameRate, (to - from) / scene.frameRate, static_cast<std::size_t>(camera)}); }
        };
        if (scene.cuts.empty()) {
            cut(0, scene.frames, scene.camera);
            return;
        }
        cut(0, scene.cuts.front().frame, scene.cuts.front().camera);
        for (std::size_t index = 0; index < scene.cuts.size(); ++index) { cut(scene.cuts[index].frame, index + 1 < scene.cuts.size() ? scene.cuts[index + 1].frame : scene.frames, scene.cuts[index].camera); }
    }

    const Scene& scene;
    BuiltScene& built;
    const std::atomic<bool>* cancel;
    std::atomic<double>* progress;
    ParallelWork work;
    std::vector<int> frames;
    std::vector<Sampled> samples;
    // How far each object has come (see advance), and how much of its time
    // making its meshes simple and writing them take; the rest checks them.
    juce::SpinLock reaching;
    std::vector<double> reached;
    static constexpr double gathering = .3, writing = .5;
    // Objects over what a project keeps of one, by object.
    std::vector<char> tooLarge;
    // The scene's cameras, each with perspective.
    std::vector<Camera> cameras;
    // The view each camera whose scene was cut to it keeps to, by camera.
    std::map<std::size_t, double> keptWithin;
    Vec3 centre;
    double unit = 1;
};
}

juce::Result build(const Scene& scene, const juce::String& name, BuiltScene& built, const std::atomic<bool>* cancel, std::atomic<double>* progress, const std::optional<SceneFrame>& as) {
    built = {};
    built.name = name;
    built.frame = as;
    return Builder(scene, built, cancel, progress).run();
}

namespace {
// A camera as it is in a project whose scene starts at `time`: its keys are
// in the project's time.
PropertyMap startingAt(const PropertyMap& properties, double time) {
    auto shifted = properties;
    for (auto& [property, curve] : shifted) {
        if (!curve.animated() || time == 0) { continue; }
        Curve moved(curve.base);
        for (auto keyframe : curve.keyframes()) {
            keyframe.time += time;
            moved.setKey(keyframe);
        }
        curve = std::move(moved);
    }
    return shifted;
}

// A still scene, showing for `length` seconds.
BuiltScene lasting(BuiltScene built, double length) {
    built.duration = length;
    for (auto& object : built.objects) { object.duration = length; }
    for (auto& cut : built.cuts) { cut.duration = length; }
    return built;
}

Id addObject(Project& project, const BuiltObject& object, double time, Id group, const std::function<Id()>& newId) {
    auto asset = std::make_shared<Asset>(*object.asset);
    asset->id = newId();
    asset->sceneObject.duration = object.duration;
    asset->name = Document::uniqueAssetName(project, asset->name);
    project.assets.push_back(asset);
    auto clip = Document::makeClip(newId(), *asset, time + object.start);
    clip.duration = object.duration;
    clip.offset = object.start;
    for (const auto& [property, curve] : object.properties) { clip.properties[property] = curve; }
    Track track;
    track.id = newId();
    track.name = asset->name.toStdString();
    track.group = group;
    track.insert(clip, project.tempo());
    const auto made = track.id;
    project.tracks.push_back(std::move(track));
    return made;
}

Id addCamera(Project& project, const BuiltCamera& camera, double time, Id group, const std::function<Id()>& newId) {
    motion::Camera made;
    made.id = newId();
    made.name = camera.name;
    made.properties = startingAt(camera.properties, time);
    made.sceneObject = {camera.link.name, motionOf(made.properties, cameraMotion)};
    made.scene = group;
    const auto id = made.id;
    project.cameras.push_back(std::move(made));
    return id;
}

void addCut(ShortHash& hash, const std::string& camera, double start, double duration) {
    hash.add(std::string_view(camera));
    for (const auto value : {start, duration}) { hash.add(std::round(value * 1.0e5)); }
}
// A scene's cuts as they are in a project, from its start, to tell whether
// they have been changed.
std::string cutsOf(const Project& project, Id group, double time) {
    ShortHash hash;
    for (const auto& cut : project.cameraCuts) {
        const auto camera = std::find_if(project.cameras.begin(), project.cameras.end(), [&](const motion::Camera& item) { return item.id == cut.camera && item.scene == group; });
        if (camera == project.cameras.end()) { continue; }
        addCut(hash, camera->sceneObject.name, cut.start - time, cut.duration);
    }
    return hash.text();
}

// Its cuts, from `time`, as much of each as no other is over.
void addCuts(Project& project, const BuiltScene& built, Id group, double time, const std::function<Id()>& newId) {
    for (const auto& cut : built.cuts) {
        const auto& name = built.cameras[cut.camera].link.name;
        const auto camera = std::find_if(project.cameras.begin(), project.cameras.end(), [&](const motion::Camera& item) { return item.scene == group && item.sceneObject.name == name; });
        if (camera == project.cameras.end()) { continue; }
        CameraCut made;
        made.id = newId();
        made.camera = camera->id;
        made.start = time + cut.start;
        made.duration = cut.duration;
        for (const auto& other : project.cameraCuts) {
            if (!(other.start < made.end() - 1.0e-9 && other.end() > made.start + 1.0e-9)) { continue; }
            const auto end = other.start > made.start ? other.start : made.end();
            if (other.start <= made.start) { made.start = std::min(other.end(), end); }
            made.duration = spanUntil(made.start, end);
        }
        if (made.duration > 1.0e-3) { project.cameraCuts.push_back(made); }
    }
    std::sort(project.cameraCuts.begin(), project.cameraCuts.end(), [](const CameraCut& a, const CameraCut& b) { return a.start < b.start; });
    // Cuts that meet do so exactly: rounding never leaves one over the next.
    for (std::size_t index = 1; index < project.cameraCuts.size(); ++index) {
        auto& previous = project.cameraCuts[index - 1];
        if (previous.end() > project.cameraCuts[index].start) { previous.duration = spanUntil(previous.start, project.cameraCuts[index].start); }
    }
}
}

Id addTo(Project& project, const BuiltScene& given, double time, const std::function<Id()>& newId) {
    const auto room = project.duration - time;
    const auto built = given.still ? lasting(given, room > .1 ? room : given.duration) : given;
    Group group;
    group.id = newId();
    group.name = built.name.isNotEmpty() ? built.name.toStdString() : "3D scene";
    group.scene = {built.file.toStdString(), built.frame.value_or(SceneFrame {}), time, built.modified, {}, {}};
    for (const auto& object : built.objects) { group.scene.brought.push_back(object.asset->sceneObject.name); }
    for (const auto& camera : built.cameras) { group.scene.brought.push_back(camera.link.name); }
    // An empty project is as long as its first scene, if that has a length.
    const auto empty = !built.still && std::all_of(project.tracks.begin(), project.tracks.end(), [](const Track& track) { return track.clips.empty(); });
    project.duration = empty ? time + built.duration : std::max(project.duration, time + built.duration);
    project.clampLoop();
    if (empty) {
        for (auto& cut : project.cameraCuts) {
            if (cut.end() > project.duration && cut.start < project.duration) { cut.duration = spanUntil(cut.start, project.duration); }
        }
        std::erase_if(project.cameraCuts, [&](const CameraCut& cut) { return cut.start >= project.duration; });
        std::erase_if(project.markers, [&](const Marker& marker) { return marker.time > project.duration; });
    }
    project.groups.push_back(group);
    for (const auto& object : built.objects) { addObject(project, object, time, group.id, newId); }
    for (const auto& camera : built.cameras) { addCamera(project, camera, time, group.id, newId); }
    // The scene is seen through its own cameras, in place of any here that
    // nobody has set up; ones that have been keep their cuts.
    const auto untouched = [&](Id camera) {
        const auto found = std::find_if(project.cameras.begin(), project.cameras.end(), [camera](const motion::Camera& item) { return item.id == camera; });
        if (found == project.cameras.end() || found->scene != 0 || found->target != 0 || found->parent != 0) { return false; }
        const motion::Camera fresh;
        return std::all_of(fresh.properties.begin(), fresh.properties.end(), [&](const auto& property) {
            const auto now = found->properties.find(property.first);
            return now != found->properties.end() && !now->second.animated() && !now->second.link.has_value() && now->second.base == property.second.base;
        }) && std::none_of(project.routes.begin(), project.routes.end(), [camera](const ModulationRoute& route) { return route.target == camera; });
    };
    if (!built.cuts.empty()) {
        std::vector<CameraCut> left;
        std::set<Id> replaced;
        const auto until = time + built.duration;
        for (const auto& cut : project.cameraCuts) {
            if (cut.end() <= time + 1.0e-9 || cut.start >= until - 1.0e-9 || !untouched(cut.camera)) {
                left.push_back(cut);
                continue;
            }
            replaced.insert(cut.camera);
            if (cut.start < time - 1.0e-9) {
                left.push_back(cut);
                left.back().duration = spanUntil(cut.start, time);
            }
            if (cut.end() > until + 1.0e-9) {
                left.push_back(cut);
                if (cut.start < time - 1.0e-9) { left.back().id = newId(); }
                left.back().start = until;
                left.back().duration = spanUntil(until, cut.end());
            }
        }
        project.cameraCuts = std::move(left);
        std::erase_if(project.cameras, [&](const motion::Camera& camera) {
            return replaced.contains(camera.id) && std::none_of(project.cameraCuts.begin(), project.cameraCuts.end(), [&](const CameraCut& cut) { return cut.camera == camera.id; });
        });
    }
    addCuts(project, built, group.id, time, newId);
    findGroup(project, group.id)->scene.cuts = cutsOf(project, group.id, time);
    return group.id;
}

Updated update(Project& project, Id id, const BuiltScene& given, const std::function<Id()>& newId, const std::set<Id>& elsewhere) {
    Updated result;
    auto* group = findGroup(project, id);
    if (group == nullptr) { return result; }
    group->scene.file = given.file.toStdString();
    group->scene.modified = given.modified;
    const auto brought = group->scene.brought;
    const auto isNew = [&brought](const std::string& name) { return std::find(brought.begin(), brought.end(), name) == brought.end(); };
    // Each of the scene's sources here, by its name in the file.
    std::map<std::string, std::shared_ptr<const Asset>> here;
    // Where its clips start from, most of them: all of it may have been moved.
    std::map<std::int64_t, int> starts;
    for (const auto& track : project.tracks) {
        if (!groupHolds(project, id, track.group)) { continue; }
        for (const auto& clip : track.clips) {
            const auto asset = findAsset(project.assets, clip.asset);
            if (asset == nullptr || asset->sceneObject.name.empty()) { continue; }
            here.try_emplace(asset->sceneObject.name, asset);
            if (clip.timeBase == ClipTimeBase::seconds && clip.rate == 1) { ++starts[std::llround((clip.start - clip.offset) * 1.0e6)]; }
        }
    }
    const auto imported = group->scene.start;
    auto time = imported;
    const auto most = std::max_element(starts.begin(), starts.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    if (most != starts.end() && !starts.contains(std::llround(imported * 1.0e6))) { time = std::max(0.0, static_cast<double>(most->first) * 1.0e-6); }
    // One without animation goes on for as long as it did.
    auto lasted = 0.0;
    for (const auto& [name, asset] : here) { lasted = std::max(lasted, asset->sceneObject.duration); }
    const auto built = given.still && lasted > 0 ? lasting(given, lasted) : given;
    auto until = 0.0;
    for (const auto& object : built.objects) {
        const auto& name = object.asset->sceneObject.name;
        const auto known = here.find(name);
        if (known == here.end()) {
            // One brought before was deleted here since, and stays so.
            if (!isNew(name)) { continue; }
            addObject(project, object, time, id, newId);
            until = std::max(until, time + object.start + object.duration);
            result.added.add(name);
            continue;
        }
        const auto before = known->second;
        auto after = std::make_shared<Asset>(*object.asset);
        after->id = before->id;
        after->sceneObject.duration = object.duration;
        after->name = before->name;
        if (elsewhere.contains(before->id)) {
            // Another composition has it too, and hasn't been updated.
            after->id = newId();
            after->name = Document::uniqueAssetName(project, before->name);
            project.assets.push_back(after);
            project.tracks.changeEach([&](const Track& track) { return groupHolds(project, id, track.group); }, [&](Track& track) {
                for (auto& clip : track.clips) {
                    if (clip.asset == before->id) { clip.asset = after->id; }
                }
            });
        } else {
            for (auto& asset : project.assets) {
                if (asset == before) { asset = after; }
            }
        }
        // Its clips move as the file now has it, unless they have been moved
        // since; everything else about them stays.
        project.tracks.changeEach([&](const Track& track) {
            return groupHolds(project, id, track.group) && std::any_of(track.clips.begin(), track.clips.end(), [&](const Clip& clip) { return clip.asset == after->id; });
        }, [&](Track& track) {
            for (auto& clip : track.clips) {
                if (clip.asset != after->id) { continue; }
                if (motionOf(clip.properties, objectMotion) != before->sceneObject.motion) {
                    result.kept.addIfNotAlreadyThere(before->name);
                } else {
                    for (const auto property : objectMotion) { clip.properties[std::string(property)] = object.properties.at(std::string(property)); }
                }
                // One that shows for as long as its object did shows for as
                // long as it now does; one trimmed since stays as it is.
                const auto& was = before->sceneObject;
                const auto same = [](double a, double b) { return std::abs(a - b) < 1.0e-6; };
                if (track.clips.size() == 1 && clip.timeBase == ClipTimeBase::seconds && clip.rate == 1 && same(clip.offset, was.start) && same(clip.duration, was.duration)) {
                    clip.start = std::max(0.0, clip.start - clip.offset + object.start);
                    clip.offset = object.start;
                    clip.duration = object.duration;
                    until = std::max(until, clip.start + clip.duration);
                }
            }
        });
    }
    // A camera's keys are in the project's time, and stay where they were made.
    const auto cutsBefore = cutsOf(project, id, imported);
    for (const auto& camera : built.cameras) {
        const auto existing = std::find_if(project.cameras.begin(), project.cameras.end(), [&](const motion::Camera& item) { return item.scene == id && item.sceneObject.name == camera.link.name; });
        if (existing == project.cameras.end()) {
            if (!isNew(camera.link.name)) { continue; }
            addCamera(project, camera, time, id, newId);
            result.added.add(juce::String(camera.name));
            continue;
        }
        if (motionOf(existing->properties, cameraMotion) != existing->sceneObject.motion) {
            result.kept.add(juce::String(existing->name));
            continue;
        }
        const auto moved = startingAt(camera.properties, imported);
        for (const auto property : cameraMotion) { existing->properties[std::string(property)] = moved.at(std::string(property)); }
        existing->sceneObject.motion = motionOf(existing->properties, cameraMotion);
    }
    // Its cuts as the file now has them, unless they have been changed here.
    group = findGroup(project, id);
    if (cutsBefore == group->scene.cuts) {
        std::vector<CameraCut> own;
        std::erase_if(project.cameraCuts, [&](const CameraCut& cut) {
            const auto ours = std::any_of(project.cameras.begin(), project.cameras.end(), [&](const motion::Camera& item) { return item.id == cut.camera && item.scene == id; });
            if (ours) { own.push_back(cut); }
            return ours;
        });
        addCuts(project, built, id, imported, newId);
        const auto cuts = cutsOf(project, id, imported);
        if (cuts == cutsBefore) {
            // The same: left as they were made.
            std::erase_if(project.cameraCuts, [&](const CameraCut& cut) { return std::any_of(project.cameras.begin(), project.cameras.end(), [&](const motion::Camera& item) { return item.id == cut.camera && item.scene == id; }); });
            project.cameraCuts.insert(project.cameraCuts.end(), own.begin(), own.end());
            std::sort(project.cameraCuts.begin(), project.cameraCuts.end(), [](const CameraCut& a, const CameraCut& b) { return a.start < b.start; });
        }
        group->scene.cuts = cuts;
    } else {
        // Said only when the file's own have changed too.
        ShortHash hash;
        for (const auto& cut : built.cuts) { addCut(hash, built.cameras[cut.camera].link.name, cut.start, cut.duration); }
        result.keptCuts = hash.text() != group->scene.cuts;
    }
    for (const auto& [name, asset] : here) {
        if (!built.tooLarge.contains(name) && std::none_of(built.objects.begin(), built.objects.end(), [&name = name](const auto& object) { return object.asset->sceneObject.name == name; })) { result.missing.add(asset->name); }
    }
    for (const auto& object : built.objects) {
        if (isNew(object.asset->sceneObject.name)) { group->scene.brought.push_back(object.asset->sceneObject.name); }
    }
    for (const auto& camera : built.cameras) {
        if (isNew(camera.link.name)) { group->scene.brought.push_back(camera.link.name); }
    }
    project.duration = std::max(project.duration, until);
    return result;
}
}
