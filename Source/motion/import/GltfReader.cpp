#include "GltfReader.h"

#include "../model/AssetKinds.h"
#include "third_party/cgltf/cgltf.h"
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <tuple>

namespace motion::scene3d {
namespace {
struct Free {
    void operator()(cgltf_data* data) const { cgltf_free(data); }
};

using Numbers = std::vector<float>;
using Turn = std::array<double, 4>;

// More than any file that can be brought in has, so that a damaged one can't
// ask for more memory than there is.
constexpr std::size_t mostElements = 100000000, mostBytes = std::size_t {1} << 31;

Place placeOf(const float* columns) {
    Place place;
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t column = 0; column < 4; ++column) { place.m[row * 4 + column] = columns[column * 4 + row]; }
    }
    return place;
}
Place placeOf(const std::array<double, 3>& at, const Turn& turn, const std::array<double, 3>& scale) {
    const auto length = std::sqrt(std::inner_product(turn.begin(), turn.end(), turn.begin(), 0.0));
    const auto x = length > 0 ? turn[0] / length : 0, y = length > 0 ? turn[1] / length : 0, z = length > 0 ? turn[2] / length : 0, w = length > 0 ? turn[3] / length : 1;
    return {{(1 - 2 * (y * y + z * z)) * scale[0], 2 * (x * y - z * w) * scale[1], 2 * (x * z + y * w) * scale[2], at[0],
        2 * (x * y + z * w) * scale[0], (1 - 2 * (x * x + z * z)) * scale[1], 2 * (y * z - x * w) * scale[2], at[1],
        2 * (x * z - y * w) * scale[0], 2 * (y * z + x * w) * scale[1], (1 - 2 * (x * x + y * y)) * scale[2], at[2]}};
}
// `inner`, inside `outer`.
Place within(const Place& outer, const Place& inner) {
    Place place;
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t column = 0; column < 4; ++column) {
            const auto* from = outer.m.data() + row * 4;
            place.m[row * 4 + column] = from[0] * inner.m[column] + from[1] * inner.m[column + 4] + from[2] * inner.m[column + 8] + (column == 3 ? from[3] : 0);
        }
    }
    return place;
}
bool finite(const Place& place) { return std::all_of(place.m.begin(), place.m.end(), [](double value) { return std::isfinite(value); }); }

// All of an accessor's numbers, `components` for each of its elements.
std::optional<Numbers> numbersOf(const cgltf_accessor* accessor, std::size_t components) {
    if (accessor == nullptr || cgltf_num_components(accessor->type) != components) { return std::nullopt; }
    Numbers numbers(accessor->count * components);
    if (cgltf_accessor_unpack_floats(accessor, numbers.data(), numbers.size()) != numbers.size()) { return std::nullopt; }
    if (!std::all_of(numbers.begin(), numbers.end(), [](float value) { return std::isfinite(value); })) { return std::nullopt; }
    return numbers;
}

// One property of one node, as an animation moves it.
struct Track {
    std::size_t node = 0;
    cgltf_animation_path_type path = cgltf_animation_path_type_invalid;
    cgltf_interpolation_type kind = cgltf_interpolation_type_linear;
    std::size_t width = 0;
    Numbers times, values;

    void at(double time, double* into) const {
        const auto next = static_cast<std::size_t>(std::upper_bound(times.begin(), times.end(), static_cast<float>(time)) - times.begin());
        const auto cubic = kind == cgltf_interpolation_type_cubic_spline;
        const auto value = [&](std::size_t key, std::size_t part) { return values.data() + (cubic ? key * 3 + part : key) * width; };
        const auto before = next == 0 ? 0 : next - 1, after = std::min(next, times.size() - 1);
        const auto* from = value(before, 1);
        const auto* to = value(after, 1);
        const auto span = static_cast<double>(times[after]) - times[before];
        const auto share = before == after || !(span > 0) || kind == cgltf_interpolation_type_step ? 0 : std::clamp((time - times[before]) / span, 0.0, 1.0);
        if (cubic && share > 0) {
            const auto* leaves = value(before, 2);
            const auto* arrives = value(after, 0);
            const auto two = share * share, three = two * share;
            for (std::size_t index = 0; index < width; ++index) {
                into[index] = (2 * three - 3 * two + 1) * from[index] + (three - 2 * two + share) * span * leaves[index] + (3 * two - 2 * three) * to[index] + (three - two) * span * arrives[index];
            }
            return;
        }
        if (path != cgltf_animation_path_type_rotation || !(share > 0)) {
            for (std::size_t index = 0; index < width; ++index) { into[index] = from[index] + (to[index] - from[index]) * share; }
            return;
        }
        // The shorter way round.
        auto along = 0.0;
        for (std::size_t index = 0; index < 4; ++index) { along += static_cast<double>(from[index]) * to[index]; }
        const auto side = along < 0 ? -1.0 : 1.0, angle = std::acos(std::min(1.0, std::abs(along)));
        const auto first = angle > 1.0e-4 ? std::sin((1 - share) * angle) / std::sin(angle) : 1 - share, second = angle > 1.0e-4 ? std::sin(share * angle) / std::sin(angle) : share;
        for (std::size_t index = 0; index < 4; ++index) { into[index] = from[index] * first + to[index] * second * side; }
    }
};

// A mesh as it is before anything bends it.
struct Shape {
    Mesh mesh;
    // How far each of its shapes moves each point.
    std::vector<std::vector<std::array<float, 3>>> targets;
    // What each point follows, `influences` for each, and how much.
    std::size_t influences = 0;
    std::vector<std::uint32_t> joints;
    Numbers weights;
};

struct Pose {
    std::vector<Place> places;
    std::vector<std::vector<double>> weights;
};

struct Source {
    // What `data` points into.
    juce::MemoryBlock file;
    std::unique_ptr<cgltf_data, Free> data;
    std::vector<Track> tracks;
    // Each node after the one it is inside.
    std::vector<std::size_t> order;
    std::vector<bool> moves;
    std::vector<std::vector<Place>> bound;
    double begin = 0, frameRate = 24;

    std::size_t indexOf(const cgltf_node* node) const { return cgltf_node_index(data.get(), node); }

    Pose at(int frame) const {
        struct Parts {
            std::array<double, 3> at {}, scale {1, 1, 1};
            Turn turn {0, 0, 0, 1};
        };
        const auto time = begin + frame / frameRate;
        std::vector<Parts> parts(data->nodes_count);
        Pose pose;
        pose.places.resize(data->nodes_count);
        pose.weights.resize(data->nodes_count);
        for (std::size_t index = 0; index < parts.size(); ++index) {
            const auto& node = data->nodes[index];
            if (node.has_translation) { std::copy_n(node.translation, 3, parts[index].at.begin()); }
            if (node.has_rotation) { std::copy_n(node.rotation, 4, parts[index].turn.begin()); }
            if (node.has_scale) { std::copy_n(node.scale, 3, parts[index].scale.begin()); }
            if (node.mesh == nullptr || node.mesh->primitives_count == 0) { continue; }
            auto& weights = pose.weights[index];
            weights.assign(node.mesh->primitives[0].targets_count, 0);
            const auto* given = node.weights != nullptr ? node.weights : node.mesh->weights;
            if (given != nullptr) { std::copy_n(given, std::min(weights.size(), node.weights != nullptr ? node.weights_count : node.mesh->weights_count), weights.begin()); }
        }
        for (const auto& track : tracks) {
            auto& moved = parts[track.node];
            track.at(time, track.path == cgltf_animation_path_type_translation ? moved.at.data() : track.path == cgltf_animation_path_type_rotation ? moved.turn.data()
                : track.path == cgltf_animation_path_type_scale ? moved.scale.data() : pose.weights[track.node].data());
        }
        for (const auto index : order) {
            const auto& node = data->nodes[index];
            const auto own = node.has_matrix ? placeOf(node.matrix) : placeOf(parts[index].at, parts[index].turn, parts[index].scale);
            pose.places[index] = node.parent != nullptr ? within(pose.places[indexOf(node.parent)], own) : own;
        }
        return pose;
    }
};

juce::String nameOf(char* name) {
    if (name == nullptr) { return {}; }
    cgltf_decode_string(name);
    return juce::String::fromUTF8(name).trim();
}

std::array<float, 3> colourOf(const cgltf_mesh& mesh) {
    for (std::size_t index = 0; index < mesh.primitives_count; ++index) {
        const auto* material = mesh.primitives[index].material;
        if (material == nullptr) { continue; }
        const auto shiny = material->has_pbr_metallic_roughness == 0 && material->has_pbr_specular_glossiness != 0;
        if (!shiny && material->has_pbr_metallic_roughness == 0) { break; }
        const auto& picture = shiny ? material->pbr_specular_glossiness.diffuse_texture : material->pbr_metallic_roughness.base_color_texture;
        if (picture.texture != nullptr) { break; }
        const auto* colour = shiny ? material->pbr_specular_glossiness.diffuse_factor : material->pbr_metallic_roughness.base_color_factor;
        return {std::clamp(colour[0], 0.0f, 1.0f), std::clamp(colour[1], 0.0f, 1.0f), std::clamp(colour[2], 0.0f, 1.0f)};
    }
    return {1, 1, 1};
}

// The corners of what a primitive draws, as triangles or lines.
bool addFaces(const cgltf_primitive& primitive, std::size_t points, std::uint32_t base, Mesh& mesh) {
    std::vector<std::uint32_t> corners(primitive.indices != nullptr ? primitive.indices->count : points);
    if (primitive.indices == nullptr) {
        std::iota(corners.begin(), corners.end(), 0u);
    } else if (cgltf_accessor_unpack_indices(primitive.indices, corners.data(), sizeof(std::uint32_t), corners.size()) != corners.size()) {
        return false;
    }
    if (!std::all_of(corners.begin(), corners.end(), [points](std::uint32_t corner) { return corner < points; })) { return false; }
    for (auto& corner : corners) { corner += base; }
    const auto triangle = [&](std::size_t first, std::size_t second, std::size_t third) {
        const std::array<std::uint32_t, 3> made {corners[first], corners[second], corners[third]};
        if (made[0] != made[1] && made[1] != made[2] && made[0] != made[2]) { mesh.triangles.push_back(made); }
    };
    const auto count = corners.size();
    switch (primitive.type) {
        case cgltf_primitive_type_triangles:
            for (std::size_t at = 0; at + 2 < count; at += 3) { triangle(at, at + 1, at + 2); }
            break;
        case cgltf_primitive_type_triangle_strip:
            for (std::size_t at = 0; at + 2 < count; ++at) { triangle(at, at + 1 + at % 2, at + 2 - at % 2); }
            break;
        case cgltf_primitive_type_triangle_fan:
            for (std::size_t at = 1; at + 1 < count; ++at) { triangle(0, at, at + 1); }
            break;
        case cgltf_primitive_type_lines:
            for (std::size_t at = 0; at + 1 < count; at += 2) { mesh.lines.push_back({corners[at], corners[at + 1]}); }
            break;
        case cgltf_primitive_type_line_strip:
        case cgltf_primitive_type_line_loop:
            for (std::size_t at = 0; at + 1 < count; ++at) { mesh.lines.push_back({corners[at], corners[at + 1]}); }
            if (primitive.type == cgltf_primitive_type_line_loop && count > 2) { mesh.lines.push_back({corners[count - 1], corners[0]}); }
            break;
        default:
            break;
    }
    return true;
}

// Nothing if it is damaged. `skinned` and `shaped` are what of it is used.
std::shared_ptr<const Shape> shapeOf(const cgltf_mesh& mesh, std::size_t jointCount, bool shaped) {
    auto shape = std::make_shared<Shape>();
    const auto skinned = jointCount > 0;
    if (shaped && mesh.primitives_count > 0) { shape->targets.resize(mesh.primitives[0].targets_count); }
    if (skinned) {
        for (std::size_t index = 0; index < mesh.primitives_count; ++index) {
            cgltf_int sets = 0;
            while (sets < 4 && cgltf_find_accessor(&mesh.primitives[index], cgltf_attribute_type_joints, sets) != nullptr) { ++sets; }
            shape->influences = std::max(shape->influences, static_cast<std::size_t>(sets) * 4);
        }
    }
    for (std::size_t index = 0; index < mesh.primitives_count; ++index) {
        const auto& primitive = mesh.primitives[index];
        const auto* positions = cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0);
        if (positions == nullptr || primitive.type == cgltf_primitive_type_points) { continue; }
        const auto read = numbersOf(positions, 3);
        if (!read.has_value()) { return nullptr; }
        const auto base = shape->mesh.points.size(), count = read->size() / 3;
        if (base + count > mostElements) { return nullptr; }
        for (std::size_t point = 0; point < count; ++point) { shape->mesh.points.push_back({(*read)[point * 3], (*read)[point * 3 + 1], (*read)[point * 3 + 2]}); }
        if (!addFaces(primitive, count, static_cast<std::uint32_t>(base), shape->mesh)) { return nullptr; }
        for (std::size_t target = 0; target < shape->targets.size(); ++target) {
            auto& moved = shape->targets[target];
            moved.resize(base + count);
            const auto& given = primitive.targets[target];
            const cgltf_attribute *const first = given.attributes, *const end = first + given.attributes_count;
            const auto* found = std::find_if(first, end, [](const cgltf_attribute& attribute) { return attribute.type == cgltf_attribute_type_position; });
            if (found == end) { continue; }
            const auto offsets = numbersOf(found->data, 3);
            if (!offsets.has_value() || offsets->size() != count * 3) { return nullptr; }
            for (std::size_t point = 0; point < count; ++point) { moved[base + point] = {(*offsets)[point * 3], (*offsets)[point * 3 + 1], (*offsets)[point * 3 + 2]}; }
        }
        shape->joints.resize((base + count) * shape->influences);
        shape->weights.resize((base + count) * shape->influences);
        for (std::size_t set = 0; set * 4 < shape->influences; ++set) {
            const auto* follows = cgltf_find_accessor(&primitive, cgltf_attribute_type_joints, static_cast<cgltf_int>(set));
            if (follows == nullptr) { break; }
            const auto much = numbersOf(cgltf_find_accessor(&primitive, cgltf_attribute_type_weights, static_cast<cgltf_int>(set)), 4);
            if (!much.has_value() || much->size() != count * 4 || follows->count != count || follows->type != cgltf_type_vec4) { return nullptr; }
            for (std::size_t point = 0; point < count; ++point) {
                std::array<cgltf_uint, 4> joints {};
                if (cgltf_accessor_read_uint(follows, point, joints.data(), 4) == 0) { return nullptr; }
                for (std::size_t each = 0; each < 4; ++each) {
                    const auto weight = (*much)[point * 4 + each];
                    if (weight != 0 && joints[each] >= jointCount) { return nullptr; }
                    const auto to = (base + point) * shape->influences + set * 4 + each;
                    shape->joints[to] = weight != 0 ? joints[each] : 0;
                    shape->weights[to] = weight;
                }
            }
        }
    }
    return shape;
}

// Which of a file's animations play. Many files have several that can't at
// once, a character's walk and its run: the one that moves the most. Blender
// writes one for each thing that moves: then all of them, together.
bool chooseAnimations(Source& source) {
    const auto& data = *source.data;
    std::vector<std::size_t> order(data.animations_count);
    std::iota(order.begin(), order.end(), std::size_t {0});
    std::stable_sort(order.begin(), order.end(), [&](std::size_t one, std::size_t other) { return data.animations[one].channels_count > data.animations[other].channels_count; });
    std::set<std::pair<const cgltf_node*, cgltf_animation_path_type>> taken;
    for (const auto index : order) {
        const auto& animation = data.animations[index];
        const cgltf_animation_channel *const first = animation.channels, *const end = first + animation.channels_count;
        const auto same = [&](const cgltf_animation_channel& channel) { return taken.contains({channel.target_node, channel.target_path}); };
        if (std::any_of(first, end, same)) { continue; }
        for (const auto* channel = first; channel != end; ++channel) {
            const auto* node = channel->target_node;
            const auto path = channel->target_path;
            if (node == nullptr || channel->sampler == nullptr || path == cgltf_animation_path_type_invalid || !taken.insert({node, path}).second) { continue; }
            const auto shapes = path == cgltf_animation_path_type_weights;
            const auto width = shapes ? (node->mesh != nullptr && node->mesh->primitives_count > 0 ? node->mesh->primitives[0].targets_count : 0) : path == cgltf_animation_path_type_rotation ? std::size_t {4} : std::size_t {3};
            if (width == 0) { continue; }
            Track track {source.indexOf(node), path, channel->sampler->interpolation, width, {}, {}};
            auto times = numbersOf(channel->sampler->input, 1);
            auto values = numbersOf(channel->sampler->output, shapes ? 1 : width);
            const auto each = track.kind == cgltf_interpolation_type_cubic_spline ? std::size_t {3} : std::size_t {1};
            if (!times.has_value() || !values.has_value() || times->empty() || values->size() != times->size() * width * each || !std::is_sorted(times->begin(), times->end())) { return false; }
            track.times = std::move(*times);
            track.values = std::move(*values);
            source.tracks.push_back(std::move(track));
        }
    }
    return true;
}

// These files say when things happen in seconds, not frames: as often as
// they have keys, when they have one for each frame as most do.
double chooseFrameRate(const std::vector<Track>& tracks) {
    std::vector<double> gaps;
    for (const auto& track : tracks) {
        for (std::size_t key = 1; key < track.times.size(); ++key) {
            const auto gap = static_cast<double>(track.times[key]) - track.times[key - 1];
            if (gap > 1.0e-4) { gaps.push_back(gap); }
        }
    }
    if (gaps.empty()) { return 30; }
    const auto middle = gaps.begin() + static_cast<std::ptrdiff_t>(gaps.size() / 2);
    std::nth_element(gaps.begin(), middle, gaps.end());
    auto rate = 1 / *middle;
    if (rate < 9.5) { return 30; }
    while (rate < 23) { rate *= 2; }
    for (const auto usual : {24.0, 25.0, 30.0, 48.0, 50.0, 60.0}) {
        if (std::abs(rate - usual) < usual * .015) { return usual; }
    }
    return std::min(rate, 60.0);
}

// What it needs of a program that reads it, beyond what is read here or makes
// no difference to its lines.
bool needsMore(const cgltf_data& data) {
    for (std::size_t index = 0; index < data.extensions_required_count; ++index) {
        const juce::String name(juce::CharPointer_UTF8(data.extensions_required[index]));
        const auto looks = name.startsWith("KHR_materials_") || name.startsWith("KHR_texture_") || name.startsWith("EXT_texture_") || name.startsWith("MSFT_texture_") || name.startsWith("KHR_lights_");
        if (!looks && name != "KHR_mesh_quantization") { return true; }
    }
    return std::any_of(data.nodes, data.nodes + data.nodes_count, [](const cgltf_node& node) { return node.has_mesh_gpu_instancing != 0; });
}

// Sizes that can be added up and multiplied without going round.
bool sensible(const cgltf_data& data) {
    return std::all_of(data.accessors, data.accessors + data.accessors_count, [](const cgltf_accessor& accessor) {
        return accessor.count > 0 && accessor.count <= mostElements && accessor.stride <= 65536 && accessor.offset <= mostBytes && (accessor.is_sparse == 0 || (accessor.sparse.count <= accessor.count && accessor.sparse.indices_byte_offset <= mostBytes && accessor.sparse.values_byte_offset <= mostBytes));
    }) && std::all_of(data.buffer_views, data.buffer_views + data.buffer_views_count, [](const cgltf_buffer_view& view) { return view.offset <= mostBytes && view.size <= mostBytes && view.stride <= 65536; })
        && std::all_of(data.buffers, data.buffers + data.buffers_count, [](const cgltf_buffer& buffer) { return buffer.size <= mostBytes; });
}

// The numbers a .glTF keeps in files beside it, and in no other folder.
cgltf_result readBeside(const cgltf_memory_options*, const cgltf_file_options* options, const char* path, cgltf_size* size, void** into) {
    const auto& scene = *static_cast<const juce::File*>(options->user_data);
    const auto name = juce::String::fromUTF8(path);
    if (!juce::File::isAbsolutePath(name)) { return cgltf_result_io_error; }
    const juce::File file(name);
    if (!file.isAChildOf(scene.getParentDirectory()) || !file.existsAsFile()) { return cgltf_result_file_not_found; }
    juce::FileInputStream input(file);
    const auto wanted = *size;
    if (!input.openedOk() || wanted == 0 || wanted > mostBytes || input.getTotalLength() < static_cast<juce::int64>(wanted)) { return cgltf_result_data_too_short; }
    auto* bytes = static_cast<char*>(std::malloc(wanted));
    if (bytes == nullptr) { return cgltf_result_out_of_memory; }
    for (std::size_t done = 0; done < wanted;) {
        const auto count = static_cast<int>(std::min<std::size_t>(wanted - done, 1 << 24));
        if (input.read(bytes + done, count) != count) {
            std::free(bytes);
            return cgltf_result_io_error;
        }
        done += static_cast<std::size_t>(count);
    }
    *into = bytes;
    return cgltf_result_success;
}

// Degrees across the longer side of a camera's picture.
double viewOf(const cgltf_camera_perspective& camera) {
    const auto across = camera.has_aspect_ratio != 0 && camera.aspect_ratio > 1 ? static_cast<double>(camera.aspect_ratio) : 1.0;
    return juce::radiansToDegrees(2 * std::atan(std::tan(camera.yfov / 2.0) * across));
}
}

juce::Result readGltf(const juce::File& file, Scene& scene, const std::atomic<bool>* cancel, const std::function<void(int, int)>& said) {
    const auto cancelled = [cancel] { return cancel != nullptr && cancel->load(); };
    const auto damaged = [&file] { return juce::Result::fail("This " + file.getFileExtension().substring(1).toUpperCase() + " file is damaged or incomplete. Export it again."); };
    if (file.getSize() > static_cast<juce::int64>(mostBytes)) { return juce::Result::fail("This 3D scene is too large to read, over 2 GB. Simplify its meshes or export fewer frames."); }
    auto source = std::make_shared<Source>();
    if (!file.loadFileAsData(source->file)) { return juce::Result::fail("Couldn't read " + file.getFileName() + "."); }
    cgltf_options options {};
    options.file.read = readBeside;
    options.file.release = [](const cgltf_memory_options*, const cgltf_file_options*, void* data) { std::free(data); };
    options.file.user_data = const_cast<juce::File*>(&file);
    cgltf_data* parsed = nullptr;
    const auto result = cgltf_parse(&options, source->file.getData(), source->file.getSize(), &parsed);
    source->data.reset(parsed);
    if (result == cgltf_result_legacy_gltf) { return juce::Result::fail("This is an old kind of glTF file. Export it as glTF 2.0."); }
    if (result != cgltf_result_success || !sensible(*source->data)) { return damaged(); }
    auto& data = *source->data;
    if (needsMore(data)) {
        return juce::Result::fail("This file is packed in a way only Blender can read. Install Blender (it's free) and add the file again, or export it without compression.");
    }
    const auto loaded = cgltf_load_buffers(&options, &data, file.getFullPathName().toRawUTF8());
    if (loaded == cgltf_result_file_not_found) { return juce::Result::fail("This glTF file keeps its shapes in a .bin file that isn't in the same folder. Put them together, or export it as GLB."); }
    if (loaded != cgltf_result_success || cgltf_validate(&data) != cgltf_result_success) { return damaged(); }
    if (cancelled()) { return juce::Result::fail("Import cancelled."); }

    // Everything in the scene that shows, from the top down.
    const auto* shown = data.scene != nullptr ? data.scene : data.scenes_count > 0 ? data.scenes : nullptr;
    if (shown != nullptr) {
        for (std::size_t index = 0; index < shown->nodes_count; ++index) { source->order.push_back(source->indexOf(shown->nodes[index])); }
    } else {
        for (std::size_t index = 0; index < data.nodes_count; ++index) {
            if (data.nodes[index].parent == nullptr) { source->order.push_back(index); }
        }
    }
    const auto roots = std::set<std::size_t>(source->order.begin(), source->order.end());
    if (roots.size() != source->order.size()) { return damaged(); }
    // What follows a skin's joints needs them, wherever they are.
    for (std::size_t index = 0; index < data.nodes_count; ++index) {
        if (data.nodes[index].parent == nullptr && !roots.contains(index)) { source->order.push_back(index); }
    }
    std::vector<bool> visible(data.nodes_count, false);
    source->moves.assign(data.nodes_count, false);
    if (!chooseAnimations(*source)) { return damaged(); }
    for (const auto& track : source->tracks) {
        if (track.path != cgltf_animation_path_type_weights) { source->moves[track.node] = true; }
    }
    for (std::size_t index = 0; index < source->order.size(); ++index) {
        const auto at = source->order[index];
        const auto& node = data.nodes[at];
        visible[at] = node.parent != nullptr ? visible[source->indexOf(node.parent)] : roots.contains(at);
        if (node.parent != nullptr && source->moves[source->indexOf(node.parent)]) { source->moves[at] = true; }
        for (std::size_t child = 0; child < node.children_count; ++child) { source->order.push_back(source->indexOf(node.children[child])); }
    }

    if (!source->tracks.empty()) {
        source->begin = std::numeric_limits<double>::infinity();
        auto end = 0.0;
        for (const auto& track : source->tracks) {
            source->begin = std::min<double>(source->begin, track.times.front());
            end = std::max<double>(end, track.times.back());
        }
        source->frameRate = chooseFrameRate(source->tracks);
        const auto framesAt = [&](double rate) { return (end - source->begin) * rate + 1; };
        // A long one is still brought whole, if fewer frames a second do it.
        for (const auto rate : {30.0, 24.0}) {
            if (framesAt(source->frameRate) > maximumSourceFrames && source->frameRate > rate) { source->frameRate = rate; }
        }
        const auto frames = std::round(framesAt(source->frameRate));
        if (!(frames >= 1)) { return damaged(); }
        if (frames > maximumSourceFrames) { return juce::Result::fail("A 3D scene can have up to 3600 frames; this has " + juce::String(frames, 0) + ". Export a shorter range."); }
        scene.frames = static_cast<int>(frames);
    } else {
        scene.frames = 1;
    }
    scene.frameRate = source->frameRate;

    source->bound.resize(data.skins_count);
    for (std::size_t index = 0; index < data.skins_count; ++index) {
        const auto& skin = data.skins[index];
        auto& bound = source->bound[index];
        bound.resize(skin.joints_count);
        if (skin.inverse_bind_matrices == nullptr) { continue; }
        const auto matrices = numbersOf(skin.inverse_bind_matrices, 16);
        if (!matrices.has_value() || matrices->size() < bound.size() * 16) { return damaged(); }
        for (std::size_t joint = 0; joint < bound.size(); ++joint) { bound[joint] = placeOf(matrices->data() + joint * 16); }
    }

    // Each node that draws something, and each that is a camera.
    struct Kept {
        std::size_t node;
        std::vector<Place> places;
    };
    std::vector<Kept> drawn, seeing;
    for (const auto index : source->order) {
        if (!visible[index]) { continue; }
        if (data.nodes[index].mesh != nullptr) { drawn.push_back({index, {}}); }
        if (data.nodes[index].camera != nullptr && data.nodes[index].camera->type != cgltf_camera_type_invalid) { seeing.push_back({index, {}}); }
    }
    for (int frame = 0; frame < scene.frames; ++frame) {
        if (frame % 32 == 0) {
            if (cancelled()) { return juce::Result::fail("Import cancelled."); }
            if (said) { said(frame, scene.frames); }
        }
        const auto pose = source->at(frame);
        if (!std::all_of(pose.places.begin(), pose.places.end(), finite)) { return damaged(); }
        for (auto* each : {&drawn, &seeing}) {
            for (auto& kept : *each) { kept.places.push_back(pose.places[kept.node]); }
        }
    }

    const auto starting = source->at(0).weights;
    std::map<std::tuple<const cgltf_mesh*, const cgltf_skin*, bool>, std::shared_ptr<const Shape>> shapes;
    for (auto& kept : drawn) {
        auto& node = data.nodes[kept.node];
        const auto* skin = node.skin != nullptr && node.skin->joints_count > 0 ? node.skin : nullptr;
        const auto reshapes = std::any_of(source->tracks.begin(), source->tracks.end(), [&](const Track& track) { return track.node == kept.node && track.path == cgltf_animation_path_type_weights; });
        const auto& still = starting[kept.node];
        const auto shaped = reshapes || std::any_of(still.begin(), still.end(), [](double weight) { return weight != 0; });
        auto& shape = shapes[{node.mesh, skin, shaped}];
        if (shape == nullptr) { shape = shapeOf(*node.mesh, skin != nullptr ? skin->joints_count : 0, shaped); }
        if (shape == nullptr) { return damaged(); }
        if (shape->mesh.empty()) { continue; }
        const auto follows = skin != nullptr && shape->influences > 0;
        const auto bends = scene.frames > 1 && (reshapes || (follows && std::any_of(skin->joints, skin->joints + skin->joints_count, [&](const cgltf_node* joint) { return source->moves[source->indexOf(joint)]; })));
        Object object;
        object.name = nameOf(node.name);
        if (object.name.isEmpty()) { object.name = nameOf(node.mesh->name); }
        object.colour = colourOf(*node.mesh);
        // A mesh that follows joints is read where it is in the scene.
        object.places = follows ? std::vector<Place> {Place {}} : std::move(kept.places);
        if (std::all_of(object.places.begin(), object.places.end(), [&](const Place& place) { return place == object.places.front(); })) { object.places.resize(1); }
        object.shown = {0};
        object.meshCount = 1;
        if (bends) {
            object.meshCount = static_cast<std::size_t>(scene.frames);
            object.shown.resize(object.meshCount);
            std::iota(object.shown.begin(), object.shown.end(), 0);
        }
        object.mesh = [source, shape, skin = follows ? skin : nullptr, node = kept.node, shaped](std::size_t index, Mesh& mesh) {
            mesh = shape->mesh;
            if (skin == nullptr && !shaped) { return juce::Result::ok(); }
            const auto pose = source->at(static_cast<int>(index));
            const auto& weights = pose.weights[node];
            for (std::size_t target = 0; target < shape->targets.size() && target < weights.size(); ++target) {
                const auto much = static_cast<float>(weights[target]);
                if (much == 0) { continue; }
                for (std::size_t point = 0; point < mesh.points.size(); ++point) {
                    for (std::size_t axis = 0; axis < 3; ++axis) { mesh.points[point][axis] += shape->targets[target][point][axis] * much; }
                }
            }
            if (skin == nullptr) { return juce::Result::ok(); }
            std::vector<Place> joints(skin->joints_count);
            const auto& bound = source->bound[cgltf_skin_index(source->data.get(), skin)];
            for (std::size_t joint = 0; joint < joints.size(); ++joint) { joints[joint] = within(pose.places[source->indexOf(skin->joints[joint])], bound[joint]); }
            for (std::size_t point = 0; point < mesh.points.size(); ++point) {
                const auto local = mesh.points[point];
                std::array<double, 3> moved {};
                auto all = 0.0;
                for (std::size_t each = point * shape->influences; each < (point + 1) * shape->influences; ++each) {
                    const double weight = shape->weights[each];
                    if (weight == 0) { continue; }
                    const auto& by = joints[shape->joints[each]].m;
                    for (std::size_t axis = 0; axis < 3; ++axis) { moved[axis] += weight * (by[axis * 4] * local[0] + by[axis * 4 + 1] * local[1] + by[axis * 4 + 2] * local[2] + by[axis * 4 + 3]); }
                    all += weight;
                }
                if (!(all > 0)) { continue; }
                for (std::size_t axis = 0; axis < 3; ++axis) { mesh.points[point][axis] = static_cast<float>(moved[axis] / all); }
            }
            return juce::Result::ok();
        };
        scene.objects.push_back(std::move(object));
    }
    if (scene.objects.empty()) { return juce::Result::fail("There are no meshes in this " + file.getFileExtension().substring(1).toUpperCase() + " file."); }
    for (auto& kept : seeing) {
        const auto& node = data.nodes[kept.node];
        const auto flat = node.camera->type == cgltf_camera_type_orthographic;
        const auto& wide = node.camera->data.orthographic;
        Camera camera {nameOf(node.name), std::move(kept.places), {flat ? 0 : viewOf(node.camera->data.perspective)}, {flat ? 2.0 * std::max(wide.xmag, wide.ymag) : 0}};
        if (!std::isfinite(camera.fieldOfView[0]) || !std::isfinite(camera.width[0])) { return damaged(); }
        if (camera.name.isEmpty()) { camera.name = "Camera"; }
        scene.cameras.push_back(std::move(camera));
    }
    scene.camera = scene.cameras.empty() ? -1 : 0;
    return juce::Result::ok();
}

bool gltfNeedsBlender(const juce::File& file) {
    juce::FileInputStream input(file);
    if (!input.openedOk()) { return false; }
    // A GLB is a header, then its description, then its numbers.
    constexpr auto glb = 0x46546c67, mostDescribed = 1 << 28;
    auto size = input.getTotalLength();
    if (input.readInt() == glb) {
        input.setPosition(12);
        size = input.readInt();
        input.readInt();
    } else {
        input.setPosition(0);
    }
    if (size <= 0 || size > mostDescribed) { return false; }
    juce::MemoryBlock described;
    input.readIntoMemoryBlock(described, static_cast<juce::pointer_sized_int>(size));
    cgltf_options options {};
    options.type = cgltf_file_type_gltf;
    cgltf_data* parsed = nullptr;
    const auto result = cgltf_parse(&options, described.getData(), described.getSize(), &parsed);
    const std::unique_ptr<cgltf_data, Free> data(parsed);
    return result == cgltf_result_success && needsMore(*data);
}
}

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#define CGLTF_IMPLEMENTATION
#include "third_party/cgltf/cgltf.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif
