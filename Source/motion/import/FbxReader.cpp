#include "FbxReader.h"

#include "../model/AssetKinds.h"
#include "third_party/ufbx/ufbx.h"
#include "../../../modules/osci_file_import/third_party/chinese_postman/ParallelWork.h"
#include <array>
#include <cmath>
#include <map>
#include <optional>

namespace motion::scene3d {
namespace {
struct Free {
    void operator()(ufbx_scene* scene) const { ufbx_free_scene(scene); }
};
using Loaded = std::unique_ptr<ufbx_scene, Free>;

juce::String textOf(const ufbx_string& text) { return juce::String::fromUTF8(text.data, static_cast<int>(text.length)); }

Place placeOf(const ufbx_matrix& matrix) {
    Place place;
    for (std::size_t column = 0; column < 4; ++column) {
        const auto& along = matrix.cols[column];
        place.m[column] = along.x;
        place.m[column + 4] = along.y;
        place.m[column + 8] = along.z;
    }
    return place;
}
bool finite(const Place& place) { return std::all_of(place.m.begin(), place.m.end(), [](double value) { return std::isfinite(value); }); }

// The file, and the animation of it that plays.
struct FreeAnimation {
    void operator()(ufbx_anim* animation) const { ufbx_free_anim(animation); }
};
struct Source {
    Loaded scene;
    // Takes put together, when it takes several to say how it all moves.
    std::unique_ptr<ufbx_anim, FreeAnimation> together;
    const ufbx_anim* animation = nullptr;
    double begin = 0, frameRate = 24;
    // Where its bending meshes' points are on each frame, frame after frame:
    // each frame is worked out once for all of them, as it takes as long as
    // for one, and there may be too many to hold.
    juce::TemporaryFile bent {".points"};
    double timeAt(int frame) const { return begin + frame / frameRate; }
    // Everything as it is on a frame.
    Loaded at(int frame, bool shapes) const {
        ufbx_evaluate_opts options {};
        options.evaluate_skinning = shapes;
        options.evaluate_caches = shapes;
        return Loaded(ufbx_evaluate_scene(scene.get(), animation, timeAt(frame), &options, nullptr));
    }
};

// How much a take moves: its curves that change.
std::size_t movesIn(const ufbx_anim_stack& stack) {
    std::size_t moves = 0;
    for (const auto* layer : stack.layers) {
        for (const auto& property : layer->anim_props) {
            for (const auto* curve : property.anim_value->curves) {
                if (curve != nullptr && curve->keyframes.count > 1 && curve->max_value - curve->min_value > 1.0e-6) { ++moves; }
            }
        }
    }
    return moves;
}

// Which of a file's takes play, and when they end. Most files have one, or
// one for the whole scene that is as long as any and moves the most. Blender
// writes one for each thing and each action, "Wheel|WheelAction", tried on
// everything: then it is each thing's own that play, together.
double chooseAnimation(Source& source) {
    const auto& scene = *source.scene;
    source.animation = scene.anim;
    double end = 0;
    std::size_t most = 0;
    const ufbx_anim_stack* best = nullptr;
    std::map<juce::String, const ufbx_anim_stack*> own;
    bool perThing = scene.anim_stacks.count > 1;
    for (const auto* stack : scene.anim_stacks) {
        const auto length = stack->time_end - stack->time_begin;
        const auto moves = movesIn(*stack);
        if (length > 0 && (best == nullptr || moves > most || (moves == most && length > best->time_end - best->time_begin))) {
            best = stack;
            most = moves;
        }
        const auto name = textOf(stack->name);
        const auto thing = name.upToFirstOccurrenceOf("|", false, false), action = name.fromFirstOccurrenceOf("|", false, false);
        perThing = perThing && action.isNotEmpty() && ufbx_find_node_len(&scene, thing.toRawUTF8(), thing.getNumBytesAsUTF8()) != nullptr;
        if (!perThing || !(length > 0)) { continue; }
        // Its own action by name, or the first when none is.
        const auto [known, isNew] = own.try_emplace(thing, stack);
        if (!isNew && action.startsWith(thing) && !textOf(known->second->name).fromFirstOccurrenceOf("|", false, false).startsWith(thing)) { known->second = stack; }
    }
    if (best == nullptr) { return end; }
    if (perThing && own.size() > 1) {
        std::vector<std::uint32_t> layers;
        source.begin = std::numeric_limits<double>::infinity();
        for (const auto& [thing, stack] : own) {
            for (auto* layer : stack->layers) {
                // Each says how its own thing moves, not what to add to that.
                layer->blended = layer->additive = false;
                layers.push_back(layer->typed_id);
            }
            source.begin = std::min(source.begin, stack->time_begin);
            end = std::max(end, stack->time_end);
        }
        ufbx_anim_opts options {};
        options.layer_ids = {layers.data(), layers.size()};
        source.together.reset(ufbx_create_anim(&scene, &options, nullptr));
        if (source.together != nullptr) {
            source.animation = source.together.get();
            return end;
        }
    }
    source.animation = best->anim;
    source.begin = best->time_begin;
    return best->time_end;
}

// Its faces as triangles, by the corners of its own points.
std::vector<std::array<std::uint32_t, 3>> trianglesOf(const ufbx_mesh& mesh) {
    std::vector<std::array<std::uint32_t, 3>> triangles;
    triangles.reserve(mesh.num_triangles);
    std::vector<std::uint32_t> corners(mesh.max_face_triangles * 3);
    for (const auto& face : mesh.faces) {
        const auto count = ufbx_triangulate_face(corners.data(), corners.size(), &mesh, face);
        for (std::uint32_t triangle = 0; triangle < count; ++triangle) {
            triangles.push_back({mesh.vertex_indices[corners[triangle * 3]], mesh.vertex_indices[corners[triangle * 3 + 1]], mesh.vertex_indices[corners[triangle * 3 + 2]]});
        }
    }
    return triangles;
}
std::vector<std::array<std::uint32_t, 2>> linesOf(const ufbx_mesh& mesh) {
    std::vector<std::array<std::uint32_t, 2>> lines;
    for (const auto& face : mesh.faces) {
        if (face.num_indices == 2) { lines.push_back({mesh.vertex_indices[face.index_begin], mesh.vertex_indices[face.index_begin + 1]}); }
    }
    return lines;
}

std::array<float, 3> colourOf(const ufbx_node& node) {
    for (const auto* material : node.materials) {
        if (material == nullptr) { continue; }
        const auto& map = material->pbr.base_color.has_value ? material->pbr.base_color : material->fbx.diffuse_color;
        if (map.has_value && !map.texture_enabled) { return {static_cast<float>(map.value_vec3.x), static_cast<float>(map.value_vec3.y), static_cast<float>(map.value_vec3.z)}; }
        break;
    }
    return {1, 1, 1};
}

// Degrees across the longer side of a camera's picture.
double viewOf(const ufbx_camera& camera) { return std::max(camera.field_of_view_deg.x, camera.field_of_view_deg.y); }
}

juce::Result readFbx(const juce::File& file, Scene& scene, const std::atomic<bool>* cancel, const std::function<void(int, int)>& said) {
    const auto cancelled = [cancel] { return cancel != nullptr && cancel->load(); };
    ufbx_load_opts options {};
    options.target_axes = ufbx_axes_right_handed_y_up;
    options.target_camera_axes = ufbx_axes_right_handed_y_up;
    options.target_unit_meters = 1;
    options.temp_allocator.memory_limit = std::size_t {4} << 30;
    options.result_allocator.memory_limit = std::size_t {4} << 30;
    // Nothing a file names is opened: only the file itself is.
    options.load_external_files = false;
    options.ignore_missing_external_files = true;
    options.progress_cb.fn = [](void* user, const ufbx_progress*) {
        const auto* stop = static_cast<const std::atomic<bool>*>(user);
        return stop != nullptr && stop->load() ? UFBX_PROGRESS_CANCEL : UFBX_PROGRESS_CONTINUE;
    };
    options.progress_cb.user = const_cast<std::atomic<bool>*>(cancel);
    ufbx_error error {};
    auto source = std::make_shared<Source>();
    source->scene.reset(ufbx_load_file(file.getFullPathName().toRawUTF8(), &options, &error));
    if (cancelled()) { return juce::Result::fail("Import cancelled."); }
    if (source->scene == nullptr) {
        return juce::Result::fail(error.type == UFBX_ERROR_UNSUPPORTED_VERSION || error.type == UFBX_ERROR_UNRECOGNIZED_FILE_FORMAT ? "This isn't an FBX file osci-motion can read. Export it as FBX 2011 or later."
            : "This FBX file is damaged or incomplete (" + textOf(error.description) + ").");
    }
    const auto& loaded = *source->scene;
    source->frameRate = loaded.settings.frames_per_second;
    if (!std::isfinite(source->frameRate) || source->frameRate < 1 || source->frameRate > 1000) { source->frameRate = 24; }
    const auto end = chooseAnimation(*source);
    const auto frames = std::llround((end - source->begin) * source->frameRate) + 1;
    if (!(frames >= 1)) { return juce::Result::fail("This FBX file's animation is damaged."); }
    if (static_cast<std::uint64_t>(frames) > maximumSourceFrames) { return juce::Result::fail("A 3D scene can have up to 3600 frames; this has " + juce::String(static_cast<juce::int64>(frames)) + ". Export a shorter range."); }
    scene.frameRate = source->frameRate;
    scene.frames = static_cast<int>(frames);

    // Each node that draws something, and each that is a camera.
    struct Kept {
        std::uint32_t node;
        bool bends;
        std::vector<Place> places;
        std::vector<int> shown;
        // How many points it has, and those of the bending ones before it.
        std::size_t points = 0, after = 0;
    };
    std::vector<Kept> drawn, seeing;
    std::vector<Camera> cameras;
    for (const auto* node : loaded.nodes) {
        if (node->mesh != nullptr && node->mesh->num_faces > 0) { drawn.push_back({node->typed_id, node->mesh->all_deformers.count > 0, {}, {}}); }
        if (node->camera != nullptr) {
            seeing.push_back({node->typed_id, false, {}, {}});
            cameras.push_back({textOf(node->name), {}, {}, {}});
        }
    }
    std::size_t bending = 0;
    for (auto& kept : drawn) {
        if (!kept.bends) { continue; }
        kept.points = loaded.nodes[kept.node]->mesh->num_vertices;
        kept.after = bending;
        bending += kept.points;
    }
    const auto unwritten = [] { return juce::Result::fail("Couldn't write to the temporary folder. Check there is free disk space."); };
    const auto bytes = static_cast<juce::int64>(bending * sizeof(std::array<float, 3>)) * scene.frames;
    if (bytes > source->bent.getFile().getParentDirectory().getBytesFreeOnVolume()) {
        return juce::Result::fail("Not enough free disk space to read this FBX file's animation: it takes " + juce::File::descriptionOfSizeInBytes(bytes) + " while it is read. Export fewer frames, or simpler meshes.");
    }
    auto output = bending > 0 ? std::make_unique<juce::FileOutputStream>(source->bent.getFile()) : nullptr;
    if (output != nullptr && !output->openedOk()) { return unwritten(); }
    // A few frames at once, taken in order.
    constexpr int atOnce = 8;
    ParallelWork work(std::min(atOnce, juce::SystemStats::getNumPhysicalCpus()));
    std::array<Loaded, atOnce> ahead;
    std::vector<std::array<float, 3>> bent(bending);
    for (int frame = 0; frame < scene.frames; ++frame) {
        if (frame % atOnce == 0) {
            if (cancelled()) { return juce::Result::fail("Import cancelled."); }
            if (said) { said(frame, scene.frames); }
            for (auto& one : ahead) { one.reset(); }
            work.forEach(static_cast<std::size_t>(std::min(atOnce, scene.frames - frame)), [&](std::size_t index) { ahead[index] = source->at(frame + static_cast<int>(index), bending > 0); });
        }
        const auto& now = ahead[static_cast<std::size_t>(frame % atOnce)];
        if (now == nullptr) { return juce::Result::fail("This FBX file's animation is damaged."); }
        for (const auto& kept : drawn) {
            if (!kept.bends) { continue; }
            const auto& node = *now->nodes[kept.node];
            const auto* mesh = node.mesh;
            if (mesh == nullptr || mesh->skinned_position.values.count != kept.points) { return juce::Result::fail("This FBX file's animation is damaged."); }
            for (std::size_t point = 0; point < kept.points; ++point) {
                const auto position = mesh->skinned_position.values[point];
                const auto at = mesh->skinned_is_local ? ufbx_transform_position(&node.geometry_to_world, position) : position;
                bent[kept.after + point] = {static_cast<float>(at.x), static_cast<float>(at.y), static_cast<float>(at.z)};
            }
        }
        if (output != nullptr && !output->write(bent.data(), bent.size() * sizeof(bent.front()))) { return unwritten(); }
        for (auto& kept : drawn) {
            const auto& node = *now->nodes[kept.node];
            // A skinned mesh comes placed in the scene.
            const auto placed = placeOf(node.geometry_to_world);
            if (!finite(placed)) { return juce::Result::fail("This FBX file's animation is damaged."); }
            kept.places.push_back(placed);
            auto visible = node.visible;
            for (const auto* parent = node.parent; parent != nullptr && visible; parent = parent->parent) { visible = parent->visible; }
            kept.shown.push_back(!visible ? -1 : kept.bends ? frame : 0);
        }
        for (std::size_t index = 0; index < seeing.size(); ++index) {
            const auto& node = *now->nodes[seeing[index].node];
            const auto& camera = *node.camera;
            const auto flat = camera.projection_mode == UFBX_PROJECTION_MODE_ORTHOGRAPHIC;
            cameras[index].places.push_back(placeOf(node.node_to_world));
            cameras[index].fieldOfView.push_back(flat ? 0 : viewOf(camera));
            cameras[index].width.push_back(flat ? std::max(camera.orthographic_size.x, camera.orthographic_size.y) : 0);
            if (!finite(cameras[index].places.back()) || !std::isfinite(cameras[index].fieldOfView.back()) || !std::isfinite(cameras[index].width.back())) { return juce::Result::fail("This FBX file's cameras are damaged."); }
        }
    }
    if (output != nullptr) {
        output->flush();
        if (output->getStatus().failed()) { return unwritten(); }
        output.reset();
    }
    scene.cameras = std::move(cameras);
    scene.camera = scene.cameras.empty() ? -1 : 0;

    for (auto& kept : drawn) {
        const auto& node = *loaded.nodes[kept.node];
        Object object;
        object.name = textOf(node.name);
        object.colour = colourOf(node);
        const auto still = std::all_of(kept.places.begin(), kept.places.end(), [&](const Place& place) { return place == kept.places.front(); });
        if (still) { kept.places.resize(1); }
        auto triangles = std::make_shared<const std::vector<std::array<std::uint32_t, 3>>>(trianglesOf(*node.mesh));
        auto lines = std::make_shared<const std::vector<std::array<std::uint32_t, 2>>>(linesOf(*node.mesh));
        if (triangles->empty() && lines->empty()) { continue; }
        object.meshCount = kept.bends ? static_cast<std::size_t>(scene.frames) : 1;
        // A mesh that bends is read where it is in the scene, so it stays put.
        object.places = kept.bends ? std::vector<Place> {Place {}} : std::move(kept.places);
        object.shown = std::move(kept.shown);
        object.mesh = [source, id = kept.node, bends = kept.bends, points = kept.points, after = kept.after, bending, triangles, lines](std::size_t index, Mesh& mesh) {
            mesh.points.clear();
            if (bends) {
                mesh.points.resize(points);
                juce::FileInputStream input(source->bent.getFile());
                const auto size = sizeof(mesh.points.front());
                if (!input.openedOk() || !input.setPosition(static_cast<juce::int64>((index * bending + after) * size))) { return juce::Result::fail("Couldn't read from the temporary folder."); }
                for (std::size_t done = 0; done < points;) {
                    const auto count = std::min<std::size_t>(points - done, 1 << 20);
                    if (input.read(mesh.points.data() + done, static_cast<int>(count * size)) != static_cast<int>(count * size)) { return juce::Result::fail("Couldn't read from the temporary folder."); }
                    done += count;
                }
            } else {
                const auto* from = source->scene->nodes[id]->mesh;
                for (const auto& at : from->vertices) { mesh.points.push_back({static_cast<float>(at.x), static_cast<float>(at.y), static_cast<float>(at.z)}); }
            }
            mesh.triangles = *triangles;
            mesh.lines = *lines;
            return juce::Result::ok();
        };
        scene.objects.push_back(std::move(object));
    }
    if (scene.objects.empty()) { return juce::Result::fail("There are no meshes in this FBX file."); }
    return juce::Result::ok();
}
}

#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Weverything"
#elif defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include "third_party/ufbx/ufbx.c"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif
