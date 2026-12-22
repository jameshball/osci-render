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
        built.frameRate = scene.frameRate;
        built.duration = scene.frames / scene.frameRate;
        const auto fixed = built.frame;
        const auto sampled = sample();
        if (sampled.failed()) { return sampled; }
        if (!frameScene(fixed)) { return juce::Result::fail("There is nothing to draw in this 3D scene: no meshes or curves that show."); }
        leaveOutCutters();
        std::vector<std::optional<BuiltObject>> made(scene.objects.size());
        std::vector<juce::Result> results(scene.objects.size(), juce::Result::ok());
        std::atomic<std::size_t> done {0};
        work.forEach(scene.objects.size(), [&](std::size_t index) {
            if (samples[index].out || cancelled()) { return; }
            results[index] = buildObject(index, made[index]);
            if (progress != nullptr) { progress->store(static_cast<double>(++done) / static_cast<double>(scene.objects.size() + 1), std::memory_order_relaxed); }
        }, true);
        if (cancelled()) { return juce::Result::fail("Import cancelled."); }
        for (const auto& result : results) {
            if (result.failed()) { return result; }
        }
        for (auto& object : made) {
            if (object.has_value()) { built.objects.push_back(std::move(*object)); }
        }
        if (built.objects.empty()) { return juce::Result::fail("There is nothing to draw in this 3D scene: no meshes or curves that show."); }
        buildCameras();
        return juce::Result::ok();
    }

private:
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
        for (int frame = 0; frame < (still ? 1 : scene.frames); ++frame) {
            const auto pose = poseOf(atFrame(object.places, frame));
            if (!pose.has_value()) {
                poses.clear();
                break;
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
        const auto rest = skewed ? Pose {} : poses[still ? 0 : static_cast<std::size_t>(first)];
        const auto stretches = std::any_of(poses.begin(), poses.end(), [&](const Pose& pose) {
            const Vec3 by {pose.scale.x / rest.scale.x, pose.scale.y / rest.scale.y, pose.scale.z / rest.scale.z};
            return std::abs(by.x - by.y) > 1.0e-4 * std::abs(by.x) || std::abs(by.y - by.z) > 1.0e-4 * std::abs(by.y);
        });
        const auto upright = stretches ? Quaternion {} : rest.rotation;
        const Vec3 size = rest.scale * unit;
        const auto mirrored = !skewed && size.x * size.y * size.z < 0;
        std::vector<Mesh> meshes(wanted.size());
        std::vector<juce::Result> results(wanted.size(), juce::Result::ok());
        work.forEach(wanted.size(), [&](std::size_t mesh) {
            if (cancelled()) { return; }
            results[mesh] = object.mesh(static_cast<std::size_t>(wanted[mesh].first), meshes[mesh]);
            if (results[mesh].failed()) { return; }
            const auto& place = atFrame(object.places, wanted[mesh].second);
            for (auto& point : meshes[mesh].points) {
                const auto local = meshanimation::at(point);
                const auto at = skewed ? placed(moved(place, local)) : upright.rotate(local.x * size.x, local.y * size.y, local.z * size.z);
                point = {static_cast<float>(at.x), static_cast<float>(at.y), static_cast<float>(at.z)};
            }
            // A mirrored surface keeps its outside out.
            if (mirrored) {
                for (auto& triangle : meshes[mesh].triangles) { std::swap(triangle[1], triangle[2]); }
            }
        }, wanted.size() > 1);
        for (const auto& read : results) {
            if (read.failed()) { return read; }
        }
        if (cancelled()) { return juce::Result::fail("Import cancelled."); }
        for (const auto& mesh : meshes) {
            const auto inside = [&](const auto& corners) { return std::all_of(corners.begin(), corners.end(), [&](std::uint32_t corner) { return corner < mesh.points.size(); }); };
            if (!std::all_of(mesh.points.begin(), mesh.points.end(), [](const auto& point) { return meshanimation::at(point).finite(); })
                || !std::all_of(mesh.triangles.begin(), mesh.triangles.end(), inside) || !std::all_of(mesh.lines.begin(), mesh.lines.end(), inside)) {
                return juce::Result::fail("The object \"" + object.name + "\" in this 3D scene is damaged. Export it again.");
            }
        }

        // What never moves turns about its own middle, wherever the file has
        // its origin: often the middle of the scene, a poor thing to turn it by.
        Vec3 pivot;
        if (still) {
            Vec3 least {1.0e300, 1.0e300, 1.0e300}, most {-1.0e300, -1.0e300, -1.0e300};
            for (const auto& point : meshes[static_cast<std::size_t>(shown[static_cast<std::size_t>(first)])].points) {
                least = {std::min<double>(least.x, point[0]), std::min<double>(least.y, point[1]), std::min<double>(least.z, point[2])};
                most = {std::max<double>(most.x, point[0]), std::max<double>(most.y, point[1]), std::max<double>(most.z, point[2])};
            }
            if (least.x <= most.x) { pivot = (least + most) * .5; }
            for (auto& mesh : meshes) {
                for (auto& point : mesh.points) { point = {static_cast<float>(point[0] - pivot.x), static_cast<float>(point[1] - pivot.y), static_cast<float>(point[2] - pivot.z)}; }
            }
        }

        meshanimation::Animation animation;
        animation.frameRate = scene.frameRate;
        animation.meshes = std::move(meshes);
        const auto rough = meshanimation::isRough(animation.meshes[animation.meshes.size() / 2]);
        reduce(animation, samples[index].closest, rough);
        if (cancelled()) { return juce::Result::fail("Import cancelled."); }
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
        asset->sceneObject = {asset->name, motionOf(made.properties, objectMotion)};
        asset->extension = meshanimation::extension;
        asset->data = meshanimation::write(animation);
        animation = {};
        if (asset->data.getSize() > maximumSourceBytes) { return juce::Result::fail("\"" + object.name + "\" is too detailed to keep in a project, over " + juce::String(static_cast<int>(maximumSourceBytes >> 20)) + " MB. Simplify it or export fewer frames."); }
        const auto decoded = decodeAsset(*asset, cancel);
        if (decoded.failed()) { return decoded; }
        made.asset = std::move(asset);
        result = std::move(made);
        return juce::Result::ok();
    }

    // Its meshes welded and made as simple as they can be without it showing,
    // a surface that only moves kept one surface.
    void reduce(meshanimation::Animation& animation, double closest, bool rough) {
        auto& meshes = animation.meshes;
        std::vector<std::size_t> starts;
        for (std::size_t mesh = 0; mesh < meshes.size(); ++mesh) {
            const auto same = mesh > 0 && meshes[mesh].points.size() == meshes[mesh - 1].points.size() && meshes[mesh].triangles == meshes[mesh - 1].triangles && meshes[mesh].lines == meshes[mesh - 1].lines;
            animation.same.push_back(same);
            if (!same) { starts.push_back(mesh); }
        }
        work.forEach(starts.size(), [&](std::size_t run) {
            if (cancelled()) { return; }
            const auto from = starts[run], to = run + 1 < starts.size() ? starts[run + 1] : meshes.size();
            Poses poses(std::make_move_iterator(meshes.begin() + static_cast<std::ptrdiff_t>(from)), std::make_move_iterator(meshes.begin() + static_cast<std::ptrdiff_t>(to)));
            weld(poses);
            if (rough) {
                for (auto& pose : poses) {
                    if (&pose != &poses.front()) { pose.triangles = poses.front().triangles; }
                    smooth(pose, 2);
                }
            }
            simplify(poses, closest * pixel * .75, mostTriangles);
            std::move(poses.begin(), poses.end(), meshes.begin() + static_cast<std::ptrdiff_t>(from));
        }, starts.size() > 1);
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

    void key(PropertyMap& properties, const char* name, const std::vector<int>& at, const std::vector<double>& values) const {
        auto& curve = properties[name];
        curve.base = values[static_cast<std::size_t>(at.front())];
        if (at.size() < 2) { return; }
        for (const auto frame : at) { curve.setKey({frame / scene.frameRate, values[static_cast<std::size_t>(frame)], Interpolation::linear}); }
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
        // Frames it isn't shown on need no keys: it waits where it next is.
        if (frameCount > 1) {
            for (int frame = 0; frame < frameCount; ++frame) {
                const auto from = static_cast<std::size_t>(std::clamp(frame, first, last));
                const auto to = static_cast<std::size_t>(frame);
                positions[to] = positions[from];
                scales[to] = scales[from];
                turns[to] = turns[from];
            }
        }
        const auto share = [](int low, int high, int frame) { return high > low ? static_cast<double>(frame - low) / (high - low) : 0.0; };
        const auto item = [](const auto& items, int frame) -> const auto& { return items[static_cast<std::size_t>(frame)]; };
        const auto positionKeys = keyFrames(frameCount, [&](int low, int high, int frame) {
            const auto blended = item(positions, low) + (item(positions, high) - item(positions, low)) * share(low, high, frame);
            return (blended - item(positions, frame)).length() / allowed;
        });
        const auto apart = [](const Quaternion& a, const Quaternion& b) { return 2 * std::acos(std::clamp(std::abs(a.dot(b)), 0.0, 1.0)); };
        const auto turnKeys = keyFrames(frameCount, [&](int low, int high, int frame) {
            return apart(Quaternion::slerp(item(turns, low), item(turns, high), share(low, high, frame)), item(turns, frame)) * std::max(reach, 1.0e-6) / allowed;
        });
        const auto scaleKeys = keyFrames(frameCount, [&](int low, int high, int frame) {
            const auto blended = item(scales, low) + (item(scales, high) - item(scales, low)) * share(low, high, frame);
            return (blended - item(scales, frame)).length() * std::max(reach, 1.0e-6) / allowed;
        });
        const auto each = [&](const char* x, const char* y, const char* z, std::vector<int> at, const std::vector<Vec3>& values) {
            if (at.size() > 1) {
                std::erase_if(at, [&](int frame) { return frame <= first || frame >= last; });
                at.insert(at.begin(), first);
                if (last > first) { at.push_back(last); }
            }
            for (std::size_t axis = 0; axis < 3; ++axis) {
                std::vector<double> along;
                for (const auto& value : values) { along.push_back(value[axis]); }
                key(properties, axis == 0 ? x : axis == 1 ? y : z, at, along);
            }
        };
        each("position.x", "position.y", "position.z", positionKeys, positions);
        each("scale.x", "scale.y", "scale.z", scaleKeys, scales);
        std::vector<Vec3> angles;
        for (const auto& turn : turns) { angles.push_back(eulerOf(turn, angles.empty() ? Vec3 {} : angles.back())); }
        each("rotation.x", "rotation.y", "rotation.z", turnKeys, angles);
    }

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
            const auto share = [](int low, int high, int frame) { return high > low ? static_cast<double>(frame - low) / (high - low) : 0.0; };
            const auto item = [](const auto& items, int frame) -> const auto& { return items[static_cast<std::size_t>(frame)]; };
            const auto count = static_cast<int>(camera.places.size());
            const auto moves = keyFrames(count, [&](int low, int high, int frame) {
                return (item(positions, low) + (item(positions, high) - item(positions, low)) * share(low, high, frame) - item(positions, frame)).length() / allowed;
            });
            const auto turned = keyFrames(count, [&](int low, int high, int frame) {
                const auto blended = item(angles, low) + (item(angles, high) - item(angles, low)) * share(low, high, frame);
                const auto off = 2 * std::acos(std::clamp(std::abs(Quaternion::fromEulerDegrees(blended.x, blended.y, blended.z).dot(item(turns, frame))), 0.0, 1.0));
                return off / (half * pixel / 3);
            });
            for (std::size_t axis = 0; axis < 3; ++axis) {
                std::vector<double> position, angle;
                for (const auto& value : positions) { position.push_back(value[axis]); }
                for (const auto& value : angles) { angle.push_back(value[axis]); }
                key(made.properties, cameraPropertySpecs[axis].id.data(), moves, position);
                key(made.properties, cameraPropertySpecs[axis + 3].id.data(), turned, angle);
            }
            std::vector<double> lens;
            const auto within = keptWithin.find(static_cast<std::size_t>(&camera - cameras.data()));
            for (const auto fov : camera.fieldOfView) { lens.push_back(std::clamp(within != keptWithin.end() ? std::min(fov, within->second) : fov, 1.0, 179.0)); }
            key(made.properties, "fov", keyFrames(static_cast<int>(lens.size()), [&](int low, int high, int frame) {
                return std::abs(item(lens, low) + (item(lens, high) - item(lens, low)) * share(low, high, frame) - item(lens, frame)) / .02;
            }), lens);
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

Id addObject(Project& project, const BuiltObject& object, double time, Id group, const std::function<Id()>& newId) {
    auto asset = std::make_shared<Asset>(*object.asset);
    asset->id = newId();
    asset->name = Document::uniqueAssetName(project, asset->name);
    project.assets.push_back(asset);
    auto clip = Document::makeClip(newId(), *asset, time + object.start);
    clip.duration = object.duration;
    clip.offset = object.start;
    clip.quaternionRotation = true;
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
}

Id addTo(Project& project, const BuiltScene& built, double time, const std::function<Id()>& newId) {
    Group group;
    group.id = newId();
    group.name = built.name.isNotEmpty() ? built.name.toStdString() : "3D scene";
    group.scene = {built.file, built.frame.value_or(SceneFrame {}), time, built.modified};
    // An empty project is as long as its first scene.
    const auto empty = std::all_of(project.tracks.begin(), project.tracks.end(), [](const Track& track) { return track.clips.empty(); });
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
    std::vector<Id> cameras;
    for (const auto& camera : built.cameras) { cameras.push_back(addCamera(project, camera, time, group.id, newId)); }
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
    for (const auto& cut : built.cuts) {
        CameraCut made;
        made.id = newId();
        made.camera = cameras[cut.camera];
        made.start = time + cut.start;
        made.duration = cut.duration;
        const auto taken = std::any_of(project.cameraCuts.begin(), project.cameraCuts.end(), [&](const CameraCut& other) { return other.start < made.end() - 1.0e-9 && other.end() > made.start + 1.0e-9; });
        if (!taken) { project.cameraCuts.push_back(made); }
    }
    std::sort(project.cameraCuts.begin(), project.cameraCuts.end(), [](const CameraCut& a, const CameraCut& b) { return a.start < b.start; });
    // Cuts that meet do so exactly: rounding never leaves one over the next.
    for (std::size_t index = 1; index < project.cameraCuts.size(); ++index) {
        auto& previous = project.cameraCuts[index - 1];
        if (previous.end() > project.cameraCuts[index].start) { previous.duration = spanUntil(previous.start, project.cameraCuts[index].start); }
    }
    return group.id;
}

Updated update(Project& project, Id id, const BuiltScene& built, const std::function<Id()>& newId) {
    Updated result;
    auto* group = findGroup(project, id);
    if (group == nullptr) { return result; }
    const auto time = group->scene.start;
    group->scene.file = built.file;
    group->scene.modified = built.modified;
    std::set<juce::String> found;
    for (const auto& object : built.objects) {
        const auto& name = object.asset->sceneObject.name;
        std::shared_ptr<const Asset> before;
        for (const auto& track : project.tracks) {
            if (!groupHolds(project, id, track.group)) { continue; }
            for (const auto& clip : track.clips) {
                const auto asset = findAsset(project.assets, clip.asset);
                if (asset != nullptr && asset->sceneObject.name == name && before == nullptr) { before = asset; }
            }
        }
        if (before == nullptr) {
            addObject(project, object, time, id, newId);
            result.added.add(name);
            continue;
        }
        found.insert(name);
        auto after = std::make_shared<Asset>(*object.asset);
        after->id = before->id;
        after->name = before->name;
        for (auto& asset : project.assets) {
            if (asset == before) { asset = after; }
        }
        // Its clips move as the file now has it, unless they have been moved
        // since; everything else about them stays.
        project.tracks.changeEach([&](const Track& track) {
            return groupHolds(project, id, track.group) && std::any_of(track.clips.begin(), track.clips.end(), [&](const Clip& clip) { return clip.asset == after->id; });
        }, [&](Track& track) {
            for (auto& clip : track.clips) {
                if (clip.asset != after->id) { continue; }
                if (motionOf(clip.properties, objectMotion) != before->sceneObject.motion) {
                    result.kept.add(before->name);
                    continue;
                }
                for (const auto property : objectMotion) { clip.properties[std::string(property)] = object.properties.at(std::string(property)); }
                // A clip as long as its object was is as long as it now is.
                if (track.clips.size() == 1 && clip.timeBase == ClipTimeBase::seconds && clip.rate == 1 && std::abs(clip.start - clip.offset - time) < 1.0e-6) {
                    clip.start = time + object.start;
                    clip.offset = object.start;
                    clip.duration = object.duration;
                }
            }
        });
    }
    for (const auto& camera : built.cameras) {
        const auto existing = std::find_if(project.cameras.begin(), project.cameras.end(), [&](const motion::Camera& item) { return item.scene == id && item.sceneObject.name == camera.link.name; });
        if (existing == project.cameras.end()) {
            addCamera(project, camera, time, id, newId);
            result.added.add(juce::String(camera.name));
            continue;
        }
        if (motionOf(existing->properties, cameraMotion) != existing->sceneObject.motion) {
            result.kept.add(juce::String(existing->name));
            continue;
        }
        const auto moved = startingAt(camera.properties, time);
        for (const auto property : cameraMotion) { existing->properties[std::string(property)] = moved.at(std::string(property)); }
        existing->sceneObject.motion = motionOf(existing->properties, cameraMotion);
    }
    for (const auto& track : project.tracks) {
        if (!groupHolds(project, id, track.group)) { continue; }
        for (const auto& clip : track.clips) {
            const auto asset = findAsset(project.assets, clip.asset);
            if (asset == nullptr || asset->sceneObject.name.isEmpty() || std::any_of(built.objects.begin(), built.objects.end(), [&](const auto& object) { return object.asset->sceneObject.name == asset->sceneObject.name; })) { continue; }
            result.missing.addIfNotAlreadyThere(asset->name);
        }
    }
    project.duration = std::max(project.duration, time + built.duration);
    return result;
}
}
