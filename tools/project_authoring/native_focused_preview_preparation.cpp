#include "native_focused_preview_preparation.hpp"
#include <noveltea/core/json_access.hpp>
#include "native_focused_room_projection.hpp"
#include "pseudo_localization.hpp"

#include "contracts.hpp"
#include "material_semantics.hpp"
#include "localization_semantics.hpp"
#include "native_authoring_resources.hpp"
#include "native_authoring_messages.hpp"
#include "native_compiled_project.hpp"
#include "native_authoring_shared.hpp"
#include "native_runtime_materials.hpp"
#include "native_runtime_media.hpp"
#include "native_runtime_paths.hpp"
#include "native_runtime_physical.hpp"
#include "source_authority.hpp"
#include "yaml_codec.hpp"

#include <noveltea/core/editor_runtime_protocol.hpp>
#include <noveltea/core/displayed_text.hpp>
#include <noveltea/core/feature_contract_graph.hpp>
#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/rich_text.hpp>
#include <noveltea/core/spatial_math.hpp>

#include <fast_float/fast_float.h>
#include <png.h>
#include <algorithm>
#include <chrono>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <numbers>
#include <fstream>
#include <span>
#include <stdexcept>
#if defined(__linux__)
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace noveltea::cli {
namespace {
using Json = jsoncons::json;
namespace json_access = core::json_access;
namespace fs = std::filesystem;
using Limits = core::editor::FocusedEditorDocumentLimits;

struct Failure : std::runtime_error {
    int code;
    std::string diagnostic_code;
    Failure(int exit_code, std::string message,
            std::string diagnostic = "focused.preparation.failed")
        : std::runtime_error(std::move(message)), code(exit_code),
          diagnostic_code(std::move(diagnostic))
    {
    }
};

// A single opaque frame keeps normal Sprite geometry and native picking while
// the import queue owns encoding. The play glyph carries dots or an alert.
std::string video_placeholder_png(bool failed)
{
    constexpr int width = 96, height = 64;
    std::array<unsigned char, width * height * 3> pixels{};
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const bool play = x >= 26 && x + 3 * std::abs(y - 32) / 2 <= 52;
            const bool status =
                failed ? (x >= 63 && x <= 68 && ((y >= 19 && y <= 35) || (y >= 40 && y <= 45)))
                       : (x >= 58 && x < 80 && (x - 58) % 8 < 5 && y >= 30 && y <= 34);
            const auto index = 3 * (y * width + x);
            pixels[index] = play || status ? 255 : failed ? 135 : 48;
            pixels[index + 1] = play || status ? 255 : failed ? 42 : 57;
            pixels[index + 2] = play || status ? 255 : failed ? 42 : 70;
        }
    }
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    image.width = width;
    image.height = height;
    image.format = PNG_FORMAT_RGB;
    png_alloc_size_t size = PNG_IMAGE_PNG_SIZE_MAX(image);
    std::string bytes(size, '\0');
    if (!png_image_write_to_memory(&image, bytes.data(), &size, 0, pixels.data(), 0, nullptr))
        throw Failure(6, "Cannot encode focused video placeholder.");
    bytes.resize(size);
    return bytes;
}

std::optional<std::array<double, 3>> model_node_position(const core::PreparedModelStaticPose& pose,
                                                         std::uint32_t node_index)
{
    const auto it = std::ranges::find_if(
        pose.nodes, [&](const auto& entry) { return entry.node == node_index; });
    if (it == pose.nodes.end())
        return std::nullopt;
    return std::array<double, 3>{double(it->world[12]), double(it->world[13]),
                                 double(it->world[14])};
}

bool is_head_node_name(std::string_view name)
{
    while (!name.empty() && (name.back() == ':' || name.back() == '_' || name.back() == '-' ||
                             name.back() == '.' || name.back() == '/' || name.back() == ' '))
        name.remove_suffix(1);
    const auto sep = name.find_last_of(":_-. /");
    const auto token = sep == std::string_view::npos ? name : name.substr(sep + 1);
    if (token.size() != 4)
        return false;
    const auto lower = [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    };
    return lower(token[0]) == 'h' && lower(token[1]) == 'e' && lower(token[2]) == 'a' &&
           lower(token[3]) == 'd';
}

struct ModelHeadFraming {
    std::array<double, 3> target_model{};
    double distance = 0;
    double fov_deg = 35.0;
};

ModelHeadFraming solve_model_head_framing(const core::PreparedModel& model,
                                          const core::ModelBindingSource& binding_source,
                                          std::uint32_t scene_index,
                                          const core::PreparedModelStaticPose& pose,
                                          std::optional<std::string_view> gaze_binding_head,
                                          const std::array<double, 3>& scale, std::uint32_t width,
                                          std::uint32_t height)
{
    const auto& bounds = *pose.world_bounds;
    const double span_x = double(bounds.max[0]) - double(bounds.min[0]);
    const double span_y = double(bounds.max[1]) - double(bounds.min[1]);
    const double span_z = double(bounds.max[2]) - double(bounds.min[2]);
    const std::array<double, 3> center{(double(bounds.min[0]) + double(bounds.max[0])) * 0.5,
                                       (double(bounds.min[1]) + double(bounds.max[1])) * 0.5,
                                       (double(bounds.min[2]) + double(bounds.max[2])) * 0.5};
    const double scale_x = std::max(1e-4, std::abs(scale[0]));
    const double scale_y = std::max(1e-4, std::abs(scale[1]));
    const double scale_z = std::max(1e-4, std::abs(scale[2]));
    const double aspect = double(width) / double(height);
    constexpr double fov_deg = 35.0;
    const double tan_half_fov = std::tan((fov_deg * 0.5) * std::numbers::pi / 180.0);

    struct HeadFrame {
        std::array<double, 3> target_model;
        double head_span;
    };
    const auto try_head_node = [&](std::uint32_t node_index) -> std::optional<HeadFrame> {
        if (span_y <= 1e-4)
            return std::nullopt;
        const auto pos = model_node_position(pose, node_index);
        if (!pos)
            return std::nullopt;
        const double raw_head_span = double(bounds.max[1]) - (*pos)[1];
        if (raw_head_span < 0.06 * span_y || raw_head_span > 0.85 * span_y || raw_head_span <= 1e-4)
            return std::nullopt;
        // VRoid rigs often place the head pivot high inside the skull; keep a
        // full-head floor so the chin and mouth remain comfortably in frame.
        const double effective_head_span = std::max(raw_head_span, span_y * 0.16);
        return HeadFrame{{(*pos)[0], (*pos)[1] + raw_head_span * 0.30, (*pos)[2]},
                         effective_head_span};
    };

    std::optional<HeadFrame> head;
    if (model.vrm) {
        if (const auto it = model.vrm->humanoid.bones.find("head");
            it != model.vrm->humanoid.bones.end())
            head = try_head_node(it->second.node);
    }
    if (!head && gaze_binding_head) {
        if (const auto resolved =
                core::resolve_model_name(binding_source, {}, core::ModelBindingKind::Node,
                                         scene_index, std::string(*gaze_binding_head)))
            head = try_head_node(resolved.value().index);
    }
    if (!head) {
        std::set<std::uint32_t> skin_joints;
        for (const auto& skin : model.skins)
            for (const auto& joint : skin.joints)
                skin_joints.insert(joint.node);
        std::vector<HeadFrame> joint_matches;
        for (const auto node_index : skin_joints) {
            if (node_index < model.nodes.size() && is_head_node_name(model.nodes[node_index].name))
                if (auto frame = try_head_node(node_index))
                    joint_matches.push_back(*frame);
        }
        if (joint_matches.size() == 1) {
            head = joint_matches.front();
        } else if (joint_matches.empty()) {
            std::vector<HeadFrame> node_matches;
            for (const auto& entry : pose.nodes) {
                if (entry.node < model.nodes.size() &&
                    is_head_node_name(model.nodes[entry.node].name))
                    if (auto frame = try_head_node(entry.node))
                        node_matches.push_back(*frame);
            }
            if (node_matches.size() == 1)
                head = node_matches.front();
        }
    }

    std::array<double, 3> target_model = center;
    double world_distance = 0;
    if (head) {
        target_model = head->target_model;
        const double world_head_span =
            std::max(0.001, head->head_span * std::max(scale_y, scale_x / aspect));
        world_distance = world_head_span * 2.5;
    } else if (span_y > 1e-4 && ((!model.skins.empty() && span_y > 1.5 * span_z) ||
                                 (span_y > 1.6 * span_x && span_y > 1.6 * span_z))) {
        const double head_span = span_y * 0.22;
        target_model = {center[0], double(bounds.max[1]) - span_y * 0.12, center[2]};
        const double world_head_span =
            std::max(0.001, head_span * std::max(scale_y, scale_x / aspect));
        world_distance = world_head_span * 2.5;
    } else {
        const double d_v = (span_y * scale_y * 1.35) / (2.0 * tan_half_fov);
        const double d_h = (span_x * scale_x * 1.35) / (2.0 * tan_half_fov * aspect);
        world_distance = std::max({d_v, d_h, 0.001}) + span_z * scale_z * 0.5;
    }
    return {target_model, world_distance, fov_deg};
}

Json build_character_preview_camera(const core::PreparedModel& model,
                                    const core::ModelBindingSource& binding_source,
                                    std::uint32_t scene_index,
                                    const core::PreparedModelStaticPose& pose, const Json& profile,
                                    std::uint32_t width, std::uint32_t height, bool head_framing)
{
    const auto& bounds = *pose.world_bounds;
    const auto transform =
        profile.contains("transform") ? profile.at("transform") : Json(Json::object());
    const auto scale =
        transform.get_value_or<std::array<double, 3>>("scale", std::array<double, 3>{1, 1, 1});
    const auto position =
        transform.get_value_or<std::array<double, 3>>("position", std::array<double, 3>{0, 0, 0});
    const auto rotation_deg = transform.get_value_or<std::array<double, 3>>(
        "rotationDeg", std::array<double, 3>{0, 0, 0});
    // Fit a conservative sphere around the aligned Model origin,
    // including rotation and nonuniform scale. Pose/Idle animation
    // remains evaluated by the realizer, never baked into this fit.
    double radius_squared = 0;
    for (std::size_t i = 0; i < 3; ++i) {
        const auto extent =
            std::max(std::abs(bounds.min[i]), std::abs(bounds.max[i])) * std::abs(scale[i]);
        radius_squared += extent * extent;
    }
    const auto full_radius = std::max(0.001, std::sqrt(radius_squared));
    if (!head_framing) {
        const auto distance = 3 * full_radius * std::max(1.0, double(height) / width);
        return Json::object(
            {{"id", "camera"},
             {"transform", Json::object({{"position", Json::array({position[0], position[1],
                                                                   position[2] + distance})}})},
             {"camera", Json::object({{"projection", "perspective-3d"},
                                      {"fovDeg", 50},
                                      {"near", distance / 100},
                                      {"far", distance * 4}})}});
    }

    std::optional<std::string> gaze_binding_head;
    if (profile.contains("gazeBinding") && profile.at("gazeBinding").is_object() &&
        profile.at("gazeBinding").contains("head") &&
        profile.at("gazeBinding").at("head").is_string())
        gaze_binding_head = profile.at("gazeBinding").at("head").as<std::string>();
    const auto head = solve_model_head_framing(model, binding_source, scene_index, pose,
                                               gaze_binding_head, scale, width, height);
    const auto& target_model = head.target_model;
    const auto world_distance = head.distance;
    const auto fov_deg = head.fov_deg;

    const core::Transform profile_transform{
        .position = {static_cast<float>(position[0]), static_cast<float>(position[1]),
                     static_cast<float>(position[2])},
        .rotation = core::euler_yxz_degrees({static_cast<float>(rotation_deg[0]),
                                             static_cast<float>(rotation_deg[1]),
                                             static_cast<float>(rotation_deg[2])}),
        .scale = {static_cast<float>(scale[0]), static_cast<float>(scale[1]),
                  static_cast<float>(scale[2])}};
    const auto profile_world =
        core::local_matrix(profile_transform).value_or(core::identity_matrix);
    const auto profile_rotation =
        core::local_matrix(core::Transform{.rotation = profile_transform.rotation})
            .value_or(core::identity_matrix);
    const auto world_target = core::transform_point(
        profile_world, {static_cast<float>(target_model[0]), static_cast<float>(target_model[1]),
                        static_cast<float>(target_model[2])});
    const auto forward =
        core::transform_vector(profile_rotation, {0.0f, 0.0f, scale[2] < 0 ? -1.0f : 1.0f});
    const auto up =
        core::transform_vector(profile_rotation, {0.0f, scale[1] < 0 ? -1.0f : 1.0f, 0.0f});
    const noveltea::Vec3 cam_pos{world_target.x + forward.x * static_cast<float>(world_distance),
                                 world_target.y + forward.y * static_cast<float>(world_distance),
                                 world_target.z + forward.z * static_cast<float>(world_distance)};
    Json cam_transform = Json::object(
        {{"position", Json::array({double(cam_pos.x), double(cam_pos.y), double(cam_pos.z)})}});
    if (const auto aim = core::solve_aim(core::Transform{.position = cam_pos},
                                         core::identity_matrix, world_target, up);
        !aim.failure) {
        const auto euler = core::canonical_euler_yxz_degrees(aim.rotation);
        if (euler.x != 0 || euler.y != 0 || euler.z != 0)
            cam_transform["rotationDeg"] =
                Json::array({double(euler.x), double(euler.y), double(euler.z)});
    }
    const auto near_clip = std::max(1e-5, world_distance / 100.0);
    const auto far_clip = std::max(world_distance * 4.0, world_distance + full_radius * 4.0);
    return Json::object({{"id", "camera"},
                         {"transform", std::move(cam_transform)},
                         {"camera", Json::object({{"projection", "perspective-3d"},
                                                  {"fovDeg", fov_deg},
                                                  {"near", near_clip},
                                                  {"far", far_clip}})}});
}

// A detached Room retains the initial world for queries, but only its
// possible visual occurrences require animation decoding. Compose may
// change visibility, not introduce new actors or change their visuals.
// Use compiled (effective) definitions, rather than reinterpreting authored
// Conditions, traits or archetypes. The worker still resolves the actual
// Room and checks every realized visual against the resulting catalog.
std::vector<core::FeatureDependency> room_visual_roots(const Json& project,
                                                       const std::string& room_id)
{
    const auto& definitions = project.at("definitions");
    const auto& rooms = definitions.at("rooms");
    const auto room = std::find_if(rooms.array_range().begin(), rooms.array_range().end(),
                                   [&](const auto& value) { return value.at("id") == room_id; });
    if (room == rooms.array_range().end())
        throw Failure(4, "Static Room is absent from the compiled initial world.");
    std::vector<core::FeatureDependency> roots;
    const auto append_animation_refs = [&](const auto& self, const Json& value) -> void {
        if (value.is_object()) {
            if ((value.contains("kind") ? value.at("kind") : Json::null()) == "animation" &&
                value.contains("id")) {
                auto id = core::AnimationId::create(value.at("id").as<std::string>());
                if (!id)
                    throw Failure(4, "Invalid compiled Room Animation reference.");
                roots.emplace_back(id.value());
            }
            for (const auto& [_, child] : value.object_range())
                self(self, child);
        } else if (value.is_array()) {
            for (const auto& child : value.array_range())
                self(self, child);
        }
    };
    const auto& mounts = project.at("roomStageMounts").at(room_id);
    std::set<std::string> characters, instances, interactables;
    for (const auto& mount : mounts.array_range()) {
        const auto identity = mount.at("stage").at("id").as<std::string>();
        auto id =
            identity.starts_with("room:")
                ? core::StageId::create_inline_stage(room_id, mount.at("slotId").as<std::string>())
                : core::StageId::create(identity);
        if (!id || id.value().text() != identity)
            throw Failure(4, "Invalid compiled Room Stage reference.");
        roots.emplace_back(id.value());
        const auto& stages = project.at("stages");
        const auto stage =
            std::find_if(stages.array_range().begin(), stages.array_range().end(),
                         [&](const auto& value) { return value.at("id") == identity; });
        if (stage == stages.array_range().end())
            throw Failure(4, "Missing compiled Room Stage.");
        const Json stage_cast = stage->contains("cast") ? stage->at("cast") : Json(Json::array());
        for (const auto& cast : stage_cast.array_range())
            characters.insert(cast.at("character").at("id").as<std::string>());
        if (mount.contains("slotClaims"))
            for (const auto& claim : mount.at("slotClaims").array_range())
                if (claim.contains("occupants"))
                    for (const auto& occupant : claim.at("occupants").array_range())
                        instances.insert(occupant.at("interactable").at("id").as<std::string>());
    }
    const auto located_in_room = [&](const Json& location) {
        return json_access::value_or(location, "kind", std::string("")) == "room" &&
               location.at("room").at("id") == room_id;
    };
    for (const auto& character : definitions.at("characters").array_range())
        if (characters.contains(character.at("id").as<std::string>()) ||
            located_in_room(character.at("initialWorldState").at("location")))
            append_animation_refs(append_animation_refs, character);
    for (const auto& instance : project.at("interactableInstances").array_range())
        if (instances.contains(instance.at("id").as<std::string>()) ||
            located_in_room(instance.at("location")))
            interactables.insert(instance.at("definition").at("id").as<std::string>());
    for (const auto& definition : definitions.at("interactables").array_range())
        if (interactables.contains(definition.at("id").as<std::string>()))
            append_animation_refs(append_animation_refs, definition.at("presentation"));
    return roots;
}

void check_cancelled(const std::function<bool()>& cancelled)
{
    if (cancelled && cancelled())
        throw Failure(6, "Focused preparation cancelled.");
}

fs::path checked_path(const fs::path& root, std::string_view relative)
{
    if (relative.empty() || relative.find_first_of("\\:") != relative.npos ||
        relative.find('\0') != relative.npos || fs::path(relative).is_absolute())
        throw Failure(4, "Invalid focused resource path: " + std::string(relative));
    auto path = root;
    for (const auto& component : fs::path(relative)) {
        if (component.empty() || component == "." || component == "..")
            throw Failure(4, "Invalid focused resource path: " + std::string(relative));
        path /= component;
        if (fs::is_symlink(fs::symlink_status(path)))
            throw Failure(5, "Focused resource has a symlink component: " + path.string());
    }
    return path;
}

std::string read_bounded(const fs::path& path, std::size_t limit, int code)
{
#if defined(__linux__)
    // A source can be replaced between path inspection and open. Never
    // block on a substituted FIFO or follow a substituted terminal symlink.
    struct SourceFile {
        int fd;
        ~SourceFile()
        {
            if (fd >= 0)
                close(fd);
        }
    } file{open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC)};
    struct stat info {};
    if (file.fd < 0 || fstat(file.fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size < 0)
        throw Failure(code, "Missing focused resource: " + path.string());
    if (static_cast<std::uint64_t>(info.st_size) > limit)
        throw Failure(4, "Focused resource exceeds byte limit: " + path.string());
    std::string bytes(static_cast<std::size_t>(info.st_size), '\0');
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto count = read(file.fd, bytes.data() + offset, bytes.size() - offset);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            throw Failure(code, "Focused resource changed while reading: " + path.string());
        offset += static_cast<std::size_t>(count);
    }
    char extra;
    ssize_t count;
    do {
        count = read(file.fd, &extra, 1);
    } while (count < 0 && errno == EINTR);
    if (count != 0)
        throw Failure(code, "Focused resource changed while reading: " + path.string());
    return bytes;
#else
    if (!fs::is_regular_file(path))
        throw Failure(code, "Missing focused resource: " + path.string());
    const auto size = fs::file_size(path);
    if (size > limit)
        throw Failure(4, "Focused resource exceeds byte limit: " + path.string());
    std::ifstream input(path, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!input || !input.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
        input.peek() != std::char_traits<char>::eof() || input.bad())
        throw Failure(code, "Focused resource changed while reading: " + path.string());
    return bytes;
#endif
}

std::string digest(std::string_view bytes)
{
    return "sha256:" + core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size())));
}

std::string read_pinned(const fs::path& root, const std::string& path, const std::string& revision)
{
    const auto file = checked_path(root, path);
    if (revision == "absent") {
        if (fs::exists(file))
            throw Failure(5, "Previously absent source appeared: " + path);
        return {};
    }
    auto bytes = read_bounded(file, Limits{}.max_resource_bytes, 5);
    if (!authoring::source_revision_matches(bytes, revision))
        throw Failure(5, "Focused source revision changed: " + path);
    return bytes;
}

void write_bytes(const fs::path& root, const std::string& path, std::string_view bytes)
{
    const auto output = checked_path(root, path);
    if (fs::exists(output))
        throw Failure(4, "Conflicting focused resource path: " + path);
    fs::create_directories(output.parent_path());
    std::ofstream stream(output, std::ios::binary | std::ios::trunc);
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    stream.close();
    if (!stream)
        throw Failure(6, "Cannot write private focused resource: " + path);
}

std::pair<std::uint32_t, std::uint32_t> output_extent(const Json& reference,
                                                      const FocusedStageOptions& options)
{
    const auto rw = reference.at("width").as<std::uint64_t>();
    const auto rh = reference.at("height").as<std::uint64_t>();
    if (!rw || !rh || rw > 10'000 || rh > 10'000 ||
        (options.width && (!*options.width || *options.width > 8192)) ||
        (options.height && (!*options.height || *options.height > 8192)))
        throw Failure(4, "Invalid focused output extent.");
    const auto round_ratio = [](std::uint64_t numerator, std::uint64_t denominator) {
        return std::max<std::uint64_t>(1, (numerator + denominator / 2) / denominator);
    };
    std::uint64_t width = options.width.value_or(static_cast<std::uint32_t>(rw));
    std::uint64_t height = options.height.value_or(static_cast<std::uint32_t>(rh));
    if (options.width && (!options.height || width * rh <= height * rw))
        height = round_ratio(width * rh, rw);
    else if (options.height)
        width = round_ratio(height * rw, rh);
    if (width > 8192 || height > 8192 || width * height > 16'777'216)
        throw Failure(4, "Focused output exceeds extent or pixel limit.");
    return {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)};
}

template<typename Id> Id checked_id(const std::string& value)
{
    const auto id = Id::create(value);
    if (!id)
        throw Failure(4, "Invalid focused resource identity: " + value);
    return id.value();
}

std::string diagnostic_message(const core::Diagnostics& diagnostics)
{
    std::string result;
    for (const auto& diagnostic : diagnostics)
        result += diagnostic.code + " " + diagnostic.source_path + diagnostic.json_pointer + ": " +
                  diagnostic.message + "\n";
    return result;
}

Json audition_initial_clips(const Json& value, bool allow_clock = false)
{
    if (!value.is_array() || value.size() > core::model_limits::clips)
        throw Failure(4, "Invalid Model audition layers.");
    Json clips = Json::array();
    for (auto layer : value.array_range()) {
        if (!layer.is_object() || !layer.contains("clip") || !layer.at("clip").is_string() ||
            layer.at("clip").as_string_view().empty() ||
            layer.at("clip").as_string_view().size() > 1024 || !layer.contains("layer") ||
            !layer.at("layer").is_int64() || layer.at("layer").as<double>() < 0 ||
            layer.at("layer").as<double>() >= core::model_layer_count)
            throw Failure(4, "Invalid Model audition layer.");
        for (const auto& [field, sample] : layer.object_range()) {
            if (field == "clip" || field == "layer")
                continue;
            if (field == "mode" && (sample == "override" || sample == "additive"))
                continue;
            if (allow_clock && field == "clock" && (sample == "gameplay" || sample == "ambient"))
                continue;
            if (field == "loopMode" &&
                (sample == "once" || sample == "loop" || sample == "ping-pong"))
                continue;
            if (field == "weight" && sample.is_number() && sample.as<double>() >= 0 &&
                sample.as<double>() <= 1)
                continue;
            if (field == "rate" && sample.is_number() && sample.as<double>() > 0 &&
                sample.as<double>() <= 64)
                continue;
            if (field == "paused" && sample.is_bool())
                continue;
            if (field == "mask" && sample.is_array() &&
                sample.size() <= core::model_limits::scene_nodes &&
                std::ranges::all_of(sample.array_range(), [](const auto& node) {
                    return node.is_string() && !node.as_string_view().empty() &&
                           node.as_string_view().size() <= 1024;
                }))
                continue;
            if (field == "fadeMs" && sample.is_int64() && sample.as<double>() >= 0 &&
                sample.as<double>() <= 10000)
                continue;
            throw Failure(4, "Invalid Model audition layer field: " + field);
        }
        layer.erase("fadeMs");
        clips.push_back(std::move(layer));
    }
    return clips;
}

struct Staging {
    fs::path sources;
    fs::path resources;
    Json revisions = Json::object();
    Json source_digests = Json::object();
    std::map<std::string, std::size_t> source_sizes;
    std::map<std::string, std::string> source_sha256;
    Json manifest = Json::array();
    std::size_t source_bytes = 0;
    std::size_t resource_bytes = 0;
    std::map<std::string, std::string> resource_paths;

    void stage_source(const std::string& path, std::string_view bytes,
                      std::string_view verified_revision = {})
    {
        if (bytes.size() > Limits{}.max_resource_bytes ||
            bytes.size() > Limits{}.max_total_resource_bytes - source_bytes)
            throw Failure(4, "Focused source snapshot exceeds byte limit.");
        write_bytes(sources, path, bytes);
        source_bytes += bytes.size();
        source_sizes[path] = bytes.size();
        const auto rev = verified_revision.empty() ? authoring::exact_source_revision(bytes)
                                                   : std::string(verified_revision);
        revisions[path] = rev;
        source_digests[path] = rev;
    }

    // Verify an unchanged pinned binary source read-only directly against root
    // without copying it into staging.sources or hard-linking the project inode
    // (hard-linking mutates st_nlink/st_ctime and fires IN_ATTRIB on Linux
    // SourceAuthority inode watches).
    void stage_direct_pinned_source(const fs::path& root, const std::string& path,
                                    const std::string& revision)
    {
        if (revisions.contains(path))
            throw Failure(4, "Conflicting focused resource path: " + path);
        const auto bytes = read_pinned(root, path, revision);
        if (bytes.size() > Limits{}.max_resource_bytes ||
            bytes.size() > Limits{}.max_total_resource_bytes - source_bytes)
            throw Failure(4, "Focused source snapshot exceeds byte limit.");
        source_bytes += bytes.size();
        source_sizes[path] = bytes.size();
        revisions[path] = revision;
        source_digests[path] = revision;
    }

    void record_resource_manifest(const std::string& path, std::size_t size, std::string hash,
                                  Json entry)
    {
        resource_bytes += size;
        entry["logicalPath"] = "project:/" + path;
        entry["contentHash"] = std::move(hash);
        entry["byteSize"] = size;
        manifest.push_back(std::move(entry));
    }

    void reserve_resource_slot(const std::string& path, std::size_t size, const Json& entry,
                               std::size_t max_bytes = Limits{}.max_resource_bytes)
    {
        if (size > max_bytes || size > Limits{}.max_resource_bytes ||
            size > Limits{}.max_total_resource_bytes - resource_bytes ||
            manifest.size() >= Limits{}.max_resources)
            throw Failure(4, "Focused resource manifest exceeds size limit.");
        const auto identity = entry.at("resourceId").as<std::string>();
        if (!resource_paths.emplace(path, identity).second)
            throw Failure(4, "Conflicting focused logical resource path: " + path);
    }

    void stage_resource(const std::string& path, std::string_view bytes, Json entry)
    {
        reserve_resource_slot(path, bytes.size(), entry);
        auto hash = digest(bytes);
        write_bytes(resources, path, bytes);
        record_resource_manifest(path, bytes.size(), std::move(hash), std::move(entry));
    }

    void stage_resource_from_file(const std::string& path, const fs::path& src, std::size_t size,
                                  std::string hash, Json entry,
                                  std::size_t max_bytes = Limits{}.max_resource_bytes)
    {
        reserve_resource_slot(path, size, entry, max_bytes);
        const auto dst = checked_path(resources, path);
        if (fs::exists(dst))
            throw Failure(4, "Conflicting focused resource path: " + path);
        fs::create_directories(dst.parent_path());
        std::error_code ec;
        fs::create_hard_link(src, dst, ec);
        if (ec) {
            ec.clear();
            fs::copy_file(src, dst, ec);
            if (ec)
                throw Failure(6, "Cannot stage private focused resource: " + path);
        }
        record_resource_manifest(path, size, std::move(hash), std::move(entry));
    }

    // Reuse already-staged private source bytes and SHA-256 without re-reading
    // or re-hashing large assets such as fonts or textures.
    void stage_resource_from_staged_source(const std::string& path, const std::string& source_path,
                                           Json entry,
                                           std::size_t max_bytes = Limits{}.max_resource_bytes)
    {
        const auto staged = checked_path(sources, source_path);
        const auto size_it = source_sizes.find(source_path);
        if (size_it == source_sizes.end()) {
            const auto bytes = read_bounded(staged, max_bytes, 4);
            stage_resource(path, bytes, std::move(entry));
            return;
        }
        auto sha_it = source_sha256.find(source_path);
        if (sha_it == source_sha256.end()) {
            const auto bytes = read_bounded(staged, max_bytes, 4);
            sha_it = source_sha256.emplace(source_path, digest(bytes)).first;
        }
        stage_resource_from_file(path, staged, size_it->second, sha_it->second, std::move(entry),
                                 max_bytes);
    }
};

std::optional<std::string> focused_model_cache_key(std::string_view asset_id,
                                                   const Json& physical_asset,
                                                   const std::string& physical_path,
                                                   const Json& revisions)
{
    const auto* source_rev = json_access::member(revisions, physical_path);
    if (!source_rev || !source_rev->is_string())
        return std::nullopt;
    Json dep_revisions = Json::object();
    if (const auto* deps = json_access::member(physical_asset, "modelDependencies");
        deps && deps->is_array()) {
        for (const auto& dep : deps->array_range()) {
            if (!dep.is_string())
                return std::nullopt;
            const auto dep_path = dep.as<std::string>();
            const auto* dep_rev = json_access::member(revisions, dep_path);
            if (!dep_rev || !dep_rev->is_string())
                return std::nullopt;
            dep_revisions[dep_path] = *dep_rev;
        }
    }
    const Json payload = Json::object({
        {"schema", "noveltea.private.prepared-model-cache.v1"},
        {"ozz",
#if NOVELTEA_ENABLE_OZZ_ANIMATION
         true
#else
         false
#endif
        },
        {"assetId", std::string(asset_id)},
        {"asset", physical_asset},
        {"sourceRevision", *source_rev},
        {"dependencies", std::move(dep_revisions)},
    });
    const auto dumped = json_access::dump(payload);
    return core::sha256_hex(std::as_bytes(std::span(dumped)));
}

bool try_stage_cached_model_files(const fs::path& cache_dir, const std::string& key,
                                  std::string_view asset_id, const std::string& main_path,
                                  const Json& main_entry, Staging& staging,
                                  const std::function<bool()>& cancelled)
{
    try {
        const auto entry_dir = cache_dir / key;
        const auto manifest_path = entry_dir / "manifest.json";
        if (fs::is_symlink(fs::symlink_status(entry_dir)) ||
            !fs::is_regular_file(fs::symlink_status(manifest_path)))
            return false;
        const auto raw = read_bounded(manifest_path, 4 * 1024 * 1024, 6);
        const auto parsed = json_access::parse(raw);
        if (!parsed || !parsed->is_object())
            return false;
        const auto& manifest = *parsed;
        if (json_access::value_or(manifest, "schema", std::string("")) !=
                "noveltea.private.prepared-model-cache" ||
            json_access::value_or(manifest, "version", 0) != 1 ||
            json_access::value_or(manifest, "key", std::string("")) != key ||
            !manifest.contains("files") || !manifest.at("files").is_array())
            return false;
        struct CachedFile {
            std::string logical_path;
            fs::path disk_path;
            std::size_t size;
            std::string hash;
        };
        std::vector<CachedFile> verified;
        for (const auto& item : manifest.at("files").array_range()) {
            check_cancelled(cancelled);
            if (!item.is_object() || !item.contains("path") || !item.at("path").is_string() ||
                !item.contains("file") || !item.at("file").is_string() || !item.contains("hash") ||
                !item.at("hash").is_string() || !item.contains("size") ||
                !item.at("size").is_uint64())
                return false;
            const auto disk_name = item.at("file").as<std::string>();
            if (disk_name.empty() || disk_name.find_first_of("/\\:") != std::string::npos ||
                disk_name == "." || disk_name == "..")
                return false;
            const auto disk_path = entry_dir / disk_name;
            const auto st = fs::symlink_status(disk_path);
            if (fs::is_symlink(st) || !fs::is_regular_file(st))
                return false;
            const auto expected_size = item.at("size").as<std::size_t>();
            if (fs::file_size(disk_path) != expected_size)
                return false;
            verified.push_back({item.at("path").as<std::string>(), disk_path, expected_size,
                                item.at("hash").as<std::string>()});
        }
        if (verified.empty())
            return false;
        for (const auto& file : verified) {
            check_cancelled(cancelled);
            if (file.logical_path == main_path) {
                staging.stage_resource_from_file(file.logical_path, file.disk_path, file.size,
                                                 file.hash, main_entry);
            } else {
                const auto filename = fs::path(file.logical_path).filename().generic_string();
                staging.stage_resource_from_file(
                    file.logical_path, file.disk_path, file.size, file.hash,
                    Json::object(
                        {{"resourceId", "model-image:" + std::string(asset_id) + ":" + filename},
                         {"sourceKind", "prepared-model-image"},
                         {"assetId", std::string(asset_id)},
                         {"kind", "model-image"}}));
            }
        }
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

void write_cached_model_files(const fs::path& cache_dir, const std::string& key,
                              const std::vector<authoring::PreparedModelFile>& files)
{
    try {
        const auto target_dir = cache_dir / key;
        if (fs::exists(target_dir / "manifest.json"))
            return;
        fs::create_directories(cache_dir);
        const auto suffix = core::sha256_hex(std::as_bytes(std::span(key))).substr(0, 12);
        const auto stage_dir =
            cache_dir /
            (".tmp-" + key.substr(0, 16) + "-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
             suffix);
        std::error_code ec;
        fs::remove_all(stage_dir, ec);
        fs::create_directories(stage_dir);
        Json entries = Json::array();
        for (std::size_t i = 0; i < files.size(); ++i) {
            const auto& file = files[i];
            const std::string disk_name = std::to_string(i) + ".bin";
            const std::string_view bytes(reinterpret_cast<const char*>(file.bytes.data()),
                                         file.bytes.size());
            write_bytes(stage_dir, disk_name, bytes);
            entries.push_back(Json::object({
                {"path", file.path},
                {"file", disk_name},
                {"size", file.bytes.size()},
                {"hash", digest(bytes)},
            }));
        }
        const Json manifest = Json::object({
            {"schema", "noveltea.private.prepared-model-cache"},
            {"version", 1},
            {"key", key},
            {"files", std::move(entries)},
        });
        write_bytes(stage_dir, "manifest.json", json_access::dump(manifest));
        fs::rename(stage_dir, target_dir, ec);
        if (ec)
            fs::remove_all(stage_dir, ec);
    } catch (const std::exception&) {
        // Caching is a best-effort optimization; ignore read-only roots or races.
    }
}
} // namespace

bool verify_focused_source_revision_map(const std::map<std::string, std::string>& source_revisions,
                                        const fs::path& project_root,
                                        const std::function<bool()>& cancelled)
{
    try {
        const auto root = fs::canonical(project_root);
        for (const auto& [path, revision] : source_revisions) {
            check_cancelled(cancelled);
            (void)read_pinned(root, path, revision);
        }
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

std::optional<std::string> read_pinned_source_revision_if_present(const fs::path& canonical_root,
                                                                  std::string_view relative_path)
{
    try {
        const auto file = checked_path(canonical_root, relative_path);
        if (!fs::exists(file))
            return std::string("absent");
        const auto bytes = read_bounded(file, Limits{}.max_resource_bytes, 5);
        return authoring::exact_source_revision(bytes);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

bool verify_focused_source_revisions(
    const authoring::ProjectSession::FocusedWorkingPreparation& snapshot,
    const fs::path& project_root, const std::function<bool()>& cancelled)
{
    if (!snapshot.accepted || !snapshot.graph_generation)
        return false;
    return verify_focused_source_revision_map(snapshot.source_revisions, project_root, cancelled);
}

FocusedPreparationResult
prepare_focused_stage(const authoring::ProjectSession::FocusedWorkingPreparation& snapshot,
                      const fs::path& project_root, const fs::path& private_root,
                      const FocusedStageOptions& options, const std::function<bool()>& cancelled)
{
    FocusedPreparationResult result;
    bool owns_sources = false;
    bool owns_resources = false;
    Staging staging;
    try {
        if (!snapshot.accepted || !snapshot.graph_generation)
            throw Failure(4, "Focused source snapshot was not admitted.");
        const bool interactive = options.context == FocusedPreparationContext::InteractiveEditor;
        if (options.id.empty() || options.request_id.empty() || options.time_ms > 86'400'000 ||
            (options.editor_sample_time_ms && *options.editor_sample_time_ms > 86'400'000) ||
            (!interactive && (options.editor_sample_time_ms || options.editor_display)))
            throw Failure(4, "Invalid focused Stage options.");
        if (fs::is_symlink(fs::symlink_status(private_root)) || !fs::is_directory(private_root) ||
            !fs::is_empty(private_root))
            throw Failure(6, "Focused preparation requires an empty private directory.");
        const auto root = fs::canonical(project_root);
        const auto private_dir = fs::canonical(private_root);
        staging.sources = private_dir / "sources";
        staging.resources = private_dir / "resources";
        owns_sources = fs::create_directory(staging.sources);
        owns_resources = fs::create_directory(staging.resources);
        if (!owns_sources || !owns_resources)
            throw Failure(6, "Cannot establish private focused resource directories.");
        auto project = json_access::parse(snapshot.project_json).value();
        const bool standalone_model = options.subject == "model";
        const bool dialogue_speech = options.subject == "dialogue-speech";
        Json dialogue_text = Json::null();
        std::string dialogue_text_path;
        std::string speaker_id;
        if (dialogue_speech) {
            const auto& block =
                project.at("dialogues").at(options.id).at("data").at("blocks").at(0);
            const auto& line = block.at("segments").at(0);
            if (!interactive || line.at("id") != options.dialogue_line)
                throw Failure(4, "Focused Dialogue speech does not match its admitted Line.");
            dialogue_text = line.at("text");
            dialogue_text_path = "/dialogues/" + options.id + "/data/blocks/@" +
                                 block.at("id").as<std::string>() + "/segments/@" +
                                 options.dialogue_line + "/text";
            if (!line.at("speaker").is_null())
                speaker_id = line.at("speaker").at("$ref").at("id").as<std::string>();
            project.erase("dialogues");
        }
        const auto character_id = dialogue_speech ? speaker_id : options.id;
        const bool character = options.subject == "character" || !speaker_id.empty();
        const bool animation = options.subject == "animation";
        const bool composition = options.subject == "composition";
        const bool standalone_layout = options.subject == "layout";
        bool room = options.subject == "room" || character;
        bool stage_cast_room = false;
        auto focused_room_id = options.id;
        const bool text_style = options.subject == "text-style";
        const bool material_preview = options.subject == "material";
        // Previewing one camera still needs the surfaces its Stage displays.
        const auto with_surface_outputs = [](const Json& stage, Json selected) {
            Json result = Json::array();
            if (stage.contains("outputs"))
                for (const auto& output : stage.at("outputs").array_range())
                    if (output.at("target").at("kind") == "surface")
                        result.push_back(output);
            result.push_back(std::move(selected));
            return result;
        };
        // CLI overrides are applied only to the private, source-pinned projection.
        const auto split_node_path = [](std::string_view path) {
            Json result = Json::array();
            if (path.starts_with('/'))
                path.remove_prefix(1);
            while (!path.empty()) {
                const auto split = path.find('/');
                const auto segment = path.substr(0, split);
                if (!core::StageNodeId::create(std::string(segment)))
                    throw Failure(4, "Invalid humanoid override Stage Node path.");
                result.push_back(segment);
                if (split == path.npos)
                    break;
                path.remove_prefix(split + 1);
                if (path.empty())
                    throw Failure(4, "Invalid humanoid override Stage Node path.");
            }
            if (result.empty())
                throw Failure(4, "Empty humanoid override Stage Node path.");
            return result;
        };
        Json gaze_override = Json::null();
        if (options.gaze_target) {
            const std::string_view spec = *options.gaze_target;
            if (spec == "none" || spec == "camera")
                gaze_override = Json::object({{"kind", spec == "none" ? "none" : "activeCamera"}});
            else if (spec.starts_with("world:")) {
                auto point = spec.substr(6);
                Json coordinates = Json::array();
                for (int i = 0; i < 3; ++i) {
                    const auto comma = point.find(',');
                    const auto part = point.substr(0, comma);
                    float coordinate = 0;
                    // libc++ floating-point from_chars needs macOS 26.
                    const auto parsed =
                        fast_float::from_chars(part.data(), part.data() + part.size(), coordinate);
                    if (parsed.ec != std::errc{} || parsed.ptr != part.data() + part.size() ||
                        !std::isfinite(coordinate) || (i == 2) != (comma == point.npos))
                        throw Failure(
                            4, "Expected --gaze-target world:x,y,z with finite coordinates.");
                    coordinates.push_back(coordinate == 0 ? 0.f : coordinate);
                    if (comma != point.npos)
                        point.remove_prefix(comma + 1);
                }
                gaze_override = Json::object({{"kind", "worldPoint"}, {"position", coordinates}});
            } else if (spec.starts_with("node:")) {
                auto path = spec.substr(5);
                Json instances = Json::array();
                while (path.find("::") != path.npos) {
                    const auto split = path.find("::");
                    instances.push_back(split_node_path(path.substr(0, split)));
                    path.remove_prefix(split + 2);
                }
                gaze_override = Json::object(
                    {{"kind", "stageNode"},
                     {"address", Json::object({{"compositionInstances", instances},
                                               {"terminal", split_node_path(path)}})}});
            } else if (spec.starts_with("anchor:") &&
                       core::RoomAnchorId::create(std::string(spec.substr(7))))
                gaze_override = Json::object({{"kind", "anchor"}, {"anchor", spec.substr(7)}});
            else
                throw Failure(
                    4, "Expected --gaze-target none|camera|world:x,y,z|node:path|anchor:id.");
        }
        Json vrma_override = Json::null();
        Json model_sample = Json::null();
        Json stage_sample = Json::null();
        Json vrma_sample = Json::null();
        std::optional<std::string> capture_speech_target_character;
        Json capture_motion_track_sample = Json::null();
        if ((options.material_shape != "cube" && options.material_shape != "plane") ||
            (!material_preview && options.material_shape != "cube"))
            throw Failure(4, "Invalid focused Material preview shape.");
        auto local_id = options.id;
        if (const auto& origin = snapshot.inline_stage_origin) {
            const auto identity = core::StageId::create_inline_stage(origin->room, origin->local);
            const auto owner_source =
                snapshot.source_revisions.find("records/rooms/" + origin->room + ".yaml");
            if (options.subject != "stage" || !identity || identity.value().text() != options.id ||
                !snapshot.owners.contains("rooms/" + origin->room) ||
                snapshot.owners.contains("stages/" + origin->local) ||
                owner_source == snapshot.source_revisions.end() || owner_source->second == "absent")
                throw Failure(4, "Invalid focused inline Stage source origin.");
            local_id = origin->local;
        }
        if (interactive &&
            (animation || options.camera || options.motion || options.width || options.height))
            throw Failure(4, "Unsupported interactive focused preparation options.");
        const auto* collection = character           ? "characters"
                                 : standalone_model  ? "assets"
                                 : material_preview  ? "materials"
                                 : animation         ? "animations"
                                 : composition       ? "compositions"
                                 : standalone_layout ? "layouts"
                                 : room              ? "rooms"
                                                     : "stages";
        if (!dialogue_speech &&
            (text_style ? (!project.contains("typography") ||
                           !project.at("typography").at("styles").contains(options.id) ||
                           options.camera || options.motion)
                        : ((!animation && !composition && !standalone_layout && !room &&
                            !standalone_model && !material_preview && options.subject != "stage") ||
                           !project.contains(collection) ||
                           // A Controller's admitted script references can
                           // bring other Stages into the pinned closure.
                           // Mount only the exact requested Stage below.
                           (animation && project.at(collection).size() != 1) ||
                           !project.at(collection).contains(local_id) ||
                           (options.subject != "stage" && options.camera) ||
                           (!animation && options.motion))))
            throw Failure(4, "Focused source snapshot does not match the requested subject.");
        // This is a private projection of the admitted working snapshot. Never
        // apply the Focus draft to the ProjectSession or its source files.
        if (!options.hotspot_focus.is_null()) {
            const auto& focus = options.hotspot_focus;
            if (!interactive || options.subject != "stage" || !focus.is_object() ||
                focus.size() != (focus.contains("motionId") ? 5 : 4) ||
                !focus.contains("nodePath") || !focus.contains("storage") ||
                !focus.contains("regions") || !focus.contains("selectedRegion"))
                throw Failure(4, "Invalid Stage Hotspot Focus projection.");
            auto& stage = project.at("stages").at(local_id).at("data");
            const auto& path = focus.at("nodePath");
            const auto& regions = focus.at("regions");
            const auto storage = focus.at("storage");
            if (stage.at("space") != "canvas-2d" || !path.is_array() || path.empty() ||
                path.size() > 128 || !regions.is_array() || regions.size() > 128 ||
                (storage != "single" && storage != "named"))
                throw Failure(4, "Invalid Stage Hotspot Focus origin or regions.");
            auto* nodes = &stage.at("nodes");
            Json* node = nullptr;
            for (const auto& id : path.array_range()) {
                if (!id.is_string() || !nodes || !nodes->is_array())
                    throw Failure(4, "Invalid Stage Hotspot Focus node path.");
                auto found = std::find_if(nodes->array_range().begin(), nodes->array_range().end(),
                                          [&](const auto& item) { return item.at("id") == id; });
                if (found == nodes->array_range().end())
                    throw Failure(4, "Stage Hotspot Focus node no longer exists.");
                node = &*found;
                nodes = node->contains("children") ? &node->at("children") : nullptr;
            }
            if (!node || !node->contains("visual") || !node->contains("bounds") ||
                node->contains("mesh") || node->contains("composition") ||
                (node->contains("inputRegion") != (storage == "single")) ||
                (storage == "single" && regions.size() > 1))
                throw Failure(4, "Stage Hotspot Focus requires a standalone planar Visual.");
            if (focus.contains("motionId")) {
                auto& visual = node->at("visual");
                if (visual.at("kind") != "animation" || !focus.at("motionId").is_string())
                    throw Failure(4, "Stage Hotspot Focus motion requires an Animation Visual.");
                // Override only the detached Visual. Native lowering and
                // validation still resolve the motion within its Animation.
                visual["motionId"] = focus.at("motionId");
            }
            std::set<std::string> ids;
            for (const auto& region : regions.array_range()) {
                if (!region.is_object() || region.at("shape") == "box" ||
                    !ids.insert(region.at("id").as<std::string>()).second ||
                    (storage == "single" && region.at("id") != node->at("id")))
                    throw Failure(4, "Invalid Stage Hotspot Focus region.");
            }
            const auto& selected = focus.at("selectedRegion");
            if (!selected.is_null() &&
                (!selected.is_string() || !ids.contains(selected.as<std::string>())))
                throw Failure(4, "Unknown selected Stage Hotspot Focus region.");
            node->erase("inputRegion");
            node->erase("inputRegions");
            if (storage == "single") {
                if (!regions.empty()) {
                    auto region = regions.at(0);
                    region.erase("id");
                    (*node)["inputRegion"] = std::move(region);
                }
            } else {
                (*node)["inputRegions"] = regions;
            }
        }
        const auto& localization = project.at("localization");
        const auto locale = options.locale.empty()
                                ? localization.at("defaultLocale").as<std::string>()
                                : options.locale;
        const bool pseudo = interactive && locale == authoring::pseudo_preview_locale;
        const auto physical_locale =
            pseudo ? localization.at("sourceLocale").as<std::string>() : locale;
        if (!localization.at("locales").contains(physical_locale))
            throw Failure(4, "Unknown focused locale: " + locale);
        if (snapshot.locale != locale)
            throw Failure(4, "Focused source snapshot was admitted for another locale.");

        std::set<std::string> model_paths;
        std::set<std::string> video_paths;
        std::set<std::string> non_direct_asset_paths;
        if (const auto* assets = json_access::member(project, "assets");
            assets && assets->is_object()) {
            for (const auto& [_, record] : assets->object_range()) {
                const auto* data = json_access::member(record, "data");
                if (!data || !data->is_object())
                    continue;
                const auto* source = json_access::member(*data, "source");
                const auto* source_path =
                    source && source->is_object() ? json_access::member(*source, "path") : nullptr;
                const auto kind = json_access::value_or(*data, "kind", std::string{});
                if (kind == "model") {
                    if (source_path && source_path->is_string())
                        model_paths.insert(source_path->as<std::string>());
                    if (const auto* deps = json_access::member(*data, "modelDependencies");
                        deps && deps->is_array()) {
                        for (const auto& dep : deps->array_range())
                            if (dep.is_string())
                                model_paths.insert(dep.as<std::string>());
                    }
                } else if (kind == "video") {
                    if (source_path && source_path->is_string())
                        video_paths.insert(source_path->as<std::string>());
                } else if (source_path && source_path->is_string()) {
                    non_direct_asset_paths.insert(source_path->as<std::string>());
                }
            }
        }
        bool has_overlaid_model = false;
        for (const auto& path : model_paths) {
            if (snapshot.text_overlays.contains(path) || snapshot.shader_overlays.contains(path)) {
                has_overlaid_model = true;
                break;
            }
        }
        bool has_overlaid_video = false;
        for (const auto& path : video_paths) {
            if (snapshot.text_overlays.contains(path) || snapshot.shader_overlays.contains(path)) {
                has_overlaid_video = true;
                break;
            }
        }
        std::set<std::string> direct_model_paths;
        if (!has_overlaid_model) {
            for (const auto& path : model_paths)
                if (!non_direct_asset_paths.contains(path) && !video_paths.contains(path))
                    direct_model_paths.insert(path);
        }
        std::set<std::string> direct_video_paths;
        if (!has_overlaid_video) {
            for (const auto& path : video_paths)
                if (!non_direct_asset_paths.contains(path) && !model_paths.contains(path))
                    direct_video_paths.insert(path);
        }

        for (const auto& [path, revision] : snapshot.source_revisions) {
            check_cancelled(cancelled);
            if (const auto text = snapshot.text_overlays.find(path);
                text != snapshot.text_overlays.end()) {
                (void)read_pinned(root, path, revision);
                staging.stage_source(path, text->second);
            } else if (const auto shader = snapshot.shader_overlays.find(path);
                       shader != snapshot.shader_overlays.end()) {
                (void)read_pinned(root, path, revision);
                staging.stage_source(path, shader->second);
            } else if (revision != "absent" &&
                       (direct_model_paths.contains(path) || direct_video_paths.contains(path))) {
                staging.stage_direct_pinned_source(root, path, revision);
            } else if (revision != "absent") {
                const auto bytes = read_pinned(root, path, revision);
                staging.stage_source(path, bytes, revision);
            } else {
                (void)read_pinned(root, path, revision);
                staging.source_digests[path] = "absent";
            }
        }
        const auto& model_source_root = has_overlaid_model ? staging.sources : root;
        const auto& media_source_root = has_overlaid_video ? staging.sources : root;
        const auto model_cache_dir = root / ".noveltea/cache/prepared-models";
        for (const auto& [path, _] : snapshot.text_overlays)
            if (!staging.revisions.contains(path))
                throw Failure(4, "Unpinned focused text overlay: " + path);
        for (const auto& [path, _] : snapshot.shader_overlays)
            if (!staging.revisions.contains(path))
                throw Failure(4, "Unpinned focused shader overlay: " + path);

        Json source_identity =
            Json::object({{"project", project}, {"sources", staging.source_digests}});
        if (snapshot.inline_stage_origin)
            source_identity["inlineStageIdentity"] = options.id;
        const auto source_revision = digest(json_access::dump(source_identity));
        // The private query world is source evidence, not part of the
        // authored presentation/resource compilation closure.
        auto controller_query_project = (project.contains("focusedControllerQueryProject")
                                             ? project.at("focusedControllerQueryProject")
                                             : Json(Json::object()));
        project.erase("focusedControllerQueryProject");
        // Private preview records can relocate members of the sorted project object.
        const auto settings = project.at("settings");
        const auto& display = settings.at("display");
        const auto reference = animation
                                   ? project.at("animations").at(options.id).at("data").at("canvas")
                                   : display.at("referenceResolution");
        auto [width, height] = interactive ? std::pair{reference.at("width").as<std::uint32_t>(),
                                                       reference.at("height").as<std::uint32_t>()}
                                           : output_extent(reference, options);
        std::string profile_name = "CLI static preview";
        if (interactive) {
            // Editor display profiles describe a logical viewport, not a
            // CLI capture allocation. Keep the authored display limit.
            if (!width || !height || width > 10'000 || height > 10'000)
                throw Failure(4, "Invalid interactive reference resolution.");
            profile_name = "project";
            if (const auto& preference = options.editor_display) {
                const auto longest = std::max(preference->aspect_width, preference->aspect_height);
                const auto shortest = std::min(preference->aspect_width, preference->aspect_height);
                if (!shortest || longest > 9'007'199'254'740'991ULL)
                    throw Failure(4, "Invalid interactive display aspect ratio.");
                const auto long_axis = std::max(width, height);
                const auto short_axis = static_cast<std::uint32_t>(std::max(
                    1.0, std::floor(double(long_axis) * double(shortest) / double(longest) + 0.5)));
                width = preference->portrait ? short_axis : long_axis;
                height = preference->portrait ? long_axis : short_axis;
                profile_name = "custom-" + std::to_string(preference->aspect_width) + "x" +
                               std::to_string(preference->aspect_height) +
                               (preference->portrait ? "-portrait" : "-landscape");
            }
        }
        if (options.vrma) {
            const auto split = options.vrma->find(':');
            const auto id = options.vrma->substr(0, split);
            if (!project.at("assets").contains(id))
                throw Failure(4, "Unknown VRMA Asset: " + id, "model.clip_unavailable");
            const auto& asset = project.at("assets").at(id).at("data");
            if (json_access::value_or(asset, "kind", std::string{}) != "model")
                throw Failure(4, "VRMA selection requires a Model Asset.",
                              "model.clip_unavailable");
            const auto prepared =
                prepare_pinned_model_asset(asset, model_source_root, staging.revisions,
                                           "/assets/" + id + "/data", &model_cache_dir, false);
            if (!prepared.model.animation_only || !prepared.model.vrma)
                throw Failure(4, "Selected Model Asset is not VRMA.", "model.clip_unavailable");
            const auto& clips = prepared.model.vrma->clips;
            if (clips.empty())
                throw Failure(4, "VRMA Asset has no clips.", "model.clip_unavailable");
            const auto name =
                split == std::string::npos ? clips.front().name : options.vrma->substr(split + 1);
            if (name.empty() || std::ranges::count(clips, name, &core::PreparedVrmaClip::name) != 1)
                throw Failure(4, "Unknown or ambiguous VRMA clip: " + name,
                              "model.clip_unavailable");
            vrma_override = Json::object(
                {{"clip", name},
                 {"clipAsset",
                  Json::object({{"$ref", Json::object({{"collection", "assets"}, {"id", id}})}})},
                 {"loopMode", options.vrma_loop ? "loop" : "once"}});
            const auto clip = std::ranges::find(clips, name, &core::PreparedVrmaClip::name);
            vrma_sample = Json::object({{"assetId", id},
                                        {"sourceRevision", prepared.binding_source.source_revision},
                                        {"name", name},
                                        {"durationMs", std::llround(clip->duration * 1000.0)},
                                        {"durationSeconds", clip->duration},
                                        {"loop", options.vrma_loop}});
        }
        const auto override_character = [&](const std::string& id, const std::string& profile_id,
                                            const std::string& pose_id,
                                            std::optional<std::string> expression_id =
                                                std::nullopt) {
            auto effective = effective_focused_authoring_record(project, "characters", id);
            auto& data = effective.at("data");
            auto& profiles = data.at("profiles");
            auto profile =
                std::find_if(profiles.array_range().begin(), profiles.array_range().end(),
                             [&](const auto& p) { return p.at("id") == profile_id; });
            if (profile == profiles.array_range().end() ||
                json_access::value_or(*profile, "kind", std::string("layered-2d")) != "model-3d")
                throw Failure(4, "Humanoid overrides require a model-3d Character Profile.");
            if (!gaze_override.is_null())
                (*profile)["gaze"] = gaze_override;
            if (!vrma_override.is_null()) {
                auto& poses = profile->at("poses");
                auto pose = std::find_if(poses.array_range().begin(), poses.array_range().end(),
                                         [&](const auto& p) { return p.at("id") == pose_id; });
                if (pose == poses.array_range().end())
                    throw Failure(4, "Unknown Character Pose: " + pose_id);
                for (const auto& [key, value] : vrma_override.object_range())
                    (*pose)[key] = value;
            }
            auto& record = project.at("characters").at(id);
            const bool inherited =
                record.contains("archetype") && !record.at("archetype").is_null();
            // Preserve archetype property inheritance in the private preview projection.
            if (inherited)
                record["archetypeOverrides"]["/data/profiles"] = profiles;
            else
                record["data"]["profiles"] = profiles;
            if (!options.expression_weights.is_null()) {
                auto& expressions = data.at("expressions");
                auto expression =
                    std::find_if(expressions.array_range().begin(), expressions.array_range().end(),
                                 [&](const auto& item) {
                                     return expression_id && item.at("id") == *expression_id;
                                 });
                if (expression == expressions.array_range().end())
                    throw Failure(4, "Unknown Character Expression for humanoid audition.");
                if (!expression->contains("profiles"))
                    (*expression)["profiles"] = Json::array();
                auto& mappings = expression->at("profiles");
                if (mappings.is_null())
                    mappings = Json::array();
                auto mapping = std::find_if(
                    mappings.array_range().begin(), mappings.array_range().end(),
                    [&](const auto& item) { return item.at("profileId") == profile_id; });
                if (mapping == mappings.array_range().end()) {
                    mappings.push_back(Json::object({{"profileId", profile_id}, {"fadeMs", 0}}));
                    mapping = std::prev(mappings.array_range().end());
                }
                (*mapping)["expressionWeights"] = options.expression_weights;
                (*mapping)["fadeMs"] = 0;
                if (inherited)
                    record["archetypeOverrides"]["/data/expressions"] = expressions;
                else
                    record["data"]["expressions"] = expressions;
            }
        };
        // Static Character previews deliberately reuse the isolated Room
        // realization route. The synthetic cast is private to this prepared
        // document; neither the source records nor their proof are changed.
        if (character) {
            if (options.character_speech_preview &&
                (!std::isfinite(*options.character_speech_preview) ||
                 *options.character_speech_preview < 0 || *options.character_speech_preview > 1))
                throw Failure(4, "Invalid Character speech preview level.");
            if (options.character_framing && *options.character_framing != "full" &&
                *options.character_framing != "head")
                throw Failure(4, "Invalid Character preview framing.");
            // The Character graph admits presentation resources, not the
            // application's bootstrap script or its gameplay side effects.
            // A compiled Room still requires a bootstrap identity; supply a
            // private, inert inline module instead of executing authored Lua.
            std::string bootstrap = "character-preview-bootstrap";
            while (project["scripts"].contains(bootstrap))
                bootstrap += "-preview";
            project["scripts"][bootstrap] = Json::object(
                {{"id", bootstrap},
                 {"label", "Character preview bootstrap"},
                 {"data", Json::object({{"source", Json::object({{"kind", "inline-lua"},
                                                                 {"source", "return {}"}})}})}});
            project["bootstrapModule"] = Json::object(
                {{"$ref", Json::object({{"collection", "scripts"}, {"id", bootstrap}})}});
            const auto effective =
                effective_focused_authoring_record(project, "characters", character_id);
            const auto& data = effective.at("data");
            const auto& defaults = data.at("defaults");
            const auto profile_id =
                options.character_profile.value_or(defaults.at("profileId").as<std::string>());
            const auto& profiles = data.at("profiles");
            const auto profile =
                std::find_if(profiles.array_range().begin(), profiles.array_range().end(),
                             [&](const auto& item) { return item.at("id") == profile_id; });
            if (profile == profiles.array_range().end())
                throw Failure(4, "Unknown Character Profile: " + profile_id);
            const auto pose_id =
                options.character_pose.value_or(profile->at("defaultPoseId").as<std::string>());
            const auto expression_id = options.character_expression.value_or(
                defaults.at("expressionId").as<std::string>());
            const auto contains_id = [](const Json& values, const std::string& id) {
                return std::ranges::any_of(values.array_range(),
                                           [&](const auto& item) { return item.at("id") == id; });
            };
            if (!contains_id(profile->at("poses"), pose_id))
                throw Failure(4, "Unknown Character Pose: " + pose_id);
            if (!contains_id(data.at("expressions"), expression_id))
                throw Failure(4, "Unknown Character Expression: " + expression_id);
            if (options.character_appearance &&
                !contains_id(data.at("appearances"), *options.character_appearance))
                throw Failure(4, "Unknown Character Appearance: " + *options.character_appearance);
            const bool world =
                json_access::value_or(*profile, "kind", std::string("layered-2d")) == "model-3d";
            if (!gaze_override.is_null() || !vrma_override.is_null() ||
                !options.expression_weights.is_null())
                override_character(options.id, profile_id, pose_id, expression_id);
            if (interactive && !world && !dialogue_speech)
                throw Failure(4, "Native Character audition requires a model-3d Profile.");
            if (options.character_idle &&
                !contains_id((data.contains("idles") ? data.at("idles") : Json(Json::array())),
                             *options.character_idle))
                throw Failure(4, "Unknown Character Idle: " + *options.character_idle);
            if (options.character_gesture &&
                !contains_id(
                    (data.contains("gestures") ? data.at("gestures") : Json(Json::array())),
                    *options.character_gesture))
                throw Failure(4, "Unknown Character Gesture: " + *options.character_gesture);
            Json camera, anchor = Json::object({{"id", "actor-anchor"}});
            if (world) {
                const auto asset_id = profile->at("asset").at("$ref").at("id").as<std::string>();
                const auto prepared = prepare_pinned_model_asset(
                    project.at("assets").at(asset_id).at("data"), model_source_root,
                    staging.revisions, "/assets/" + asset_id + "/data", &model_cache_dir, false);
                const auto& model = prepared.model;
                std::optional<std::string> scene_name;
                if (profile->contains("scene"))
                    scene_name = profile->at("scene").as<std::string>();
                const auto scene = core::resolve_model_scene(
                    prepared.binding_source, model.default_scene,
                    scene_name ? std::optional<std::string_view>{*scene_name} : std::nullopt);
                if (!scene)
                    throw Failure(4, "Character Model scene is unresolved.",
                                  "model.scene_selection");
                const auto pose = core::evaluate_static_model_pose(
                    model, core::prepared_model_geometry_bounds(model),
                    {scene.value(), std::nullopt, false, {}}, core::identity_matrix);
                if (!pose || !pose.value().world_bounds)
                    throw Failure(4, "Character Model has no visible geometry.");
                camera = build_character_preview_camera(
                    model, prepared.binding_source, scene.value(), pose.value(), *profile, width,
                    height, options.character_framing == "head");
            } else {
                camera = Json::object(
                    {{"id", "camera"},
                     {"camera",
                      Json::object({{"projection", "canvas-2d"},
                                    {"referenceSize", Json::array({reference.at("width"),
                                                                   reference.at("height")})}})}});
                anchor["transform"] =
                    Json::object({{"position", Json::array({reference.at("width").as<double>() / 2,
                                                            reference.at("height"), 0})}});
            }
            Json cast = Json::object(
                {{"id", "preview-actor"},
                 {"node", Json::array({"actor-anchor"})},
                 {"character", Json::object({{"$ref", Json::object({{"collection", "characters"},
                                                                    {"id", character_id}})}})},
                 {"condition", Json::object({{"kind", "always"}})},
                 {"profileId", profile_id},
                 {"poseId", pose_id},
                 {"expressionId", expression_id},
                 {"visible", true}});
            if (options.character_appearance)
                cast["appearanceId"] = *options.character_appearance;
            if (options.character_idle)
                cast["idleId"] = *options.character_idle;
            if (options.character_expression_weight)
                cast["weight"] = *options.character_expression_weight;
            Json nodes = Json::array({camera, anchor});
            if (world) {
                // Lit Model materials render black without a light.
                nodes.push_back(Json::object({{"id", "preview-ambient"},
                                              {"light", Json::object({{"kind", "hemisphere"},
                                                                      {"skyColor", "#ffffff"},
                                                                      {"groundColor", "#b0b0b0"},
                                                                      {"intensity", 0.35}})}}));
                nodes.push_back(Json::object(
                    {{"id", "preview-key"},
                     {"transform", Json::object({{"rotationDeg", Json::array({-20, -30, 0})}})},
                     {"light",
                      Json::object(
                          {{"kind", "directional"}, {"color", "#ffffff"}, {"intensity", 0.65}})}}));
            }
            const auto stage_id = options.id;
            project["stages"][stage_id] =
                Json::object({{"id", stage_id},
                              {"label", "Character preview"},
                              {"data", Json::object({{"kind", "stage"},
                                                     {"space", world ? "world-3d" : "canvas-2d"},
                                                     {"nodes", std::move(nodes)},
                                                     {"cast", Json::array({cast})}})}});
            Json lifecycle = Json::object({{"canEnter", Json::object({{"kind", "always"}})},
                                           {"canLeave", Json::object({{"kind", "always"}})}});
            for (const auto* field : {"beforeEnter", "afterEnter", "beforeLeave", "afterLeave",
                                      "onEnterRejected", "onLeaveRejected"})
                lifecycle[field] = Json::array();
            project["rooms"][options.id] = Json::object(
                {{"id", options.id},
                 {"label", "Character preview"},
                 {"traits", Json::array()},
                 {"localProperties", Json::array()},
                 {"data",
                  Json::object(
                      {{"kind", "room"},
                       {"displayName", "Character preview"},
                       {"description", Json::object({{"markup", "plain"},
                                                     {"source", Json::object({{"kind", "inline"},
                                                                              {"text", ""}})}})},
                       {"scriptHooks", Json::array()},
                       {"exits", Json::array()},
                       {"features", Json::array()},
                       {"lifecycle", lifecycle},
                       {"stages",
                        Json::array({Json::object(
                            {{"slotId", "preview"},
                             {"stage",
                              Json::object({{"$ref", Json::object({{"collection", "stages"},
                                                                   {"id", stage_id}})}})}})})}})}});
            // Character audition is independent of saved/initial world Location
            // or visibility. These values are private runtime initial state.
            for (auto& record_entry : project["characters"].object_range())
                record_entry.value()["data"]["initialWorldState"] =
                    Json::object({{"location", Json::object({{"kind", "unplaced"}})},
                                  {"enabled", true},
                                  {"visible", true}});
        }
        std::optional<std::uint32_t> model_clip = options.model_clip;
        const auto parse_capture_motion_track = [&]() -> std::optional<Json> {
            if (!options.capture_motion_track_id && !options.capture_motion_track_yaml)
                return std::nullopt;
            if (options.capture_motion_track_id) {
                const auto& id = *options.capture_motion_track_id;
                if (!project.contains("motion-tracks") || !project.at("motion-tracks").contains(id))
                    throw Failure(4, "Unknown Motion Track: " + id, "motion.missing_track");
                auto track_data = project.at("motion-tracks").at(id).at("data");
                capture_motion_track_sample = Json::object(
                    {{"id", id},
                     {"durationMs", track_data.at("durationMs")},
                     {"loop", json_access::value_or(track_data, "loop", std::string("once"))}});
                return track_data;
            }
            const auto label = options.capture_motion_track_label.value_or("motion-track.yaml");
            const auto parsed = authoring::open_yaml_source(*options.capture_motion_track_yaml);
            if (!parsed.accepted) {
                const auto message =
                    parsed.error.empty() ? std::string("Invalid Motion Track YAML.") : parsed.error;
                throw Failure(4, label + ": " + message, "motion.invalid_track");
            }
            auto raw_opt = json_access::parse(parsed.source_json);
            if (!raw_opt || !raw_opt->is_object())
                throw Failure(4, label + ": Expected a Motion Track YAML object.",
                              "motion.invalid_track");
            Json envelope;
            if (raw_opt->contains("data") && raw_opt->at("data").is_object()) {
                envelope = std::move(*raw_opt);
                auto& data = envelope.at("data");
                if (data.contains("kind")) {
                    if (!data.at("kind").is_string() ||
                        data.at("kind").as<std::string>() != "motion-track")
                        throw Failure(4, label + ": Expected data.kind to be 'motion-track'.",
                                      "motion.invalid_track");
                    data.erase("kind");
                }
                if (!envelope.contains("id"))
                    envelope["id"] = "capture-motion-track";
                if (!envelope.contains("label"))
                    envelope["label"] = label;
            } else {
                auto bare = std::move(*raw_opt);
                if (bare.contains("kind")) {
                    if (!bare.at("kind").is_string() ||
                        bare.at("kind").as<std::string>() != "motion-track")
                        throw Failure(4, label + ": Expected kind to be 'motion-track'.",
                                      "motion.invalid_track");
                    bare.erase("kind");
                }
                envelope = Json::object(
                    {{"id", "capture-motion-track"}, {"label", label}, {"data", std::move(bare)}});
            }
            const auto validated =
                authoring::validate_spatial_source("motion-tracks", json_access::dump(envelope));
            if (!validated.accepted) {
                const auto message = validated.diagnostics.empty()
                                         ? "Invalid Motion Track YAML."
                                         : validated.diagnostics.front().message;
                throw Failure(4, label + ": " + message, "motion.invalid_track");
            }
            auto effective = json_access::parse(validated.effective_json).value();
            auto track_data = effective.at("data");
            capture_motion_track_sample = Json::object(
                {{"durationMs", track_data.at("durationMs")},
                 {"loop", json_access::value_or(track_data, "loop", std::string("once"))}});
            return track_data;
        };
        const auto inspect_motion_targets = [](const Json& track_data) -> std::pair<bool, bool> {
            bool has_self = false, has_path = false;
            const auto walk = [&](const auto& self, const Json& node) -> void {
                if (!node.is_object())
                    return;
                if (node.contains("target")) {
                    const auto& target = node.at("target");
                    if (target.is_string() && target.as<std::string>() == "self")
                        has_self = true;
                    else if (target.is_array() && !target.empty())
                        has_path = true;
                }
                if (node.contains("children") && node.at("children").is_array())
                    for (const auto& child : node.at("children").array_range())
                        self(self, child);
            };
            if (track_data.contains("root"))
                walk(walk, track_data.at("root"));
            return {has_self, has_path};
        };
        const auto append_inline_motion = [](Json& owner_container, const Json& target_path,
                                             Json& target_node, Json track_data) {
            // Inline Stage/Composition Motion Tracks validate every channel against
            // local node paths, so bind any `self` targets to the resolved binding path.
            const auto bind_self = [&](const auto& self, Json& node) -> void {
                if (!node.is_object())
                    return;
                if (node.contains("target") && node.at("target").is_string() &&
                    node.at("target").as<std::string>() == "self")
                    node["target"] = target_path;
                if (node.contains("children") && node.at("children").is_array())
                    for (auto& child : node.at("children").array_range())
                        self(self, child);
            };
            if (track_data.contains("root"))
                bind_self(bind_self, track_data.at("root"));
            if (!owner_container.contains("motionTracks") ||
                !owner_container.at("motionTracks").is_array())
                owner_container["motionTracks"] = Json::array();
            auto& tracks = owner_container.at("motionTracks");
            std::string track_id = "capture-motion-track";
            for (std::size_t suffix = 1; std::ranges::any_of(tracks.array_range(),
                                                             [&](const auto& item) {
                                                                 return item.is_object() &&
                                                                        item.contains("id") &&
                                                                        item.at("id") == track_id;
                                                             });
                 ++suffix)
                track_id = "capture-motion-track-" + std::to_string(suffix);
            track_data.erase("kind");
            track_data["id"] = track_id;
            tracks.push_back(std::move(track_data));
            if (!target_node.contains("motion") || !target_node.at("motion").is_array())
                target_node["motion"] = Json::array();
            auto& entries = target_node.at("motion");
            if (entries.size() >= core::max_ambient_motion_entries)
                throw Failure(4, "Target Stage Node already has the maximum of 8 Ambient Motion "
                                 "Entries.");
            std::string entry_id = "capture-motion";
            for (std::size_t suffix = 1; std::ranges::any_of(entries.array_range(),
                                                             [&](const auto& item) {
                                                                 return item.is_object() &&
                                                                        item.contains("id") &&
                                                                        item.at("id") == entry_id;
                                                             });
                 ++suffix)
                entry_id = "capture-motion-" + std::to_string(suffix);
            entries.push_back(
                Json::object({{"id", entry_id},
                              {"track", Json::object({{"kind", "inline"}, {"id", track_id}})},
                              {"enabled", true},
                              {"playbackRate", 1.0}}));
        };
        const auto synthesize_capture_character = [&](Json& stage_data, const Json& node_path,
                                                      Json& target_node,
                                                      Json* capture_track) -> std::string {
            if (!project.contains("characters") || !project.at("characters").is_object())
                project["characters"] = Json::object();
            std::string char_id = "capture-speaker";
            for (std::size_t suffix = 1; project["characters"].contains(char_id); ++suffix)
                char_id = "capture-speaker-" + std::to_string(suffix);
            const auto bare_ref_id = [](const Json& ref) -> std::string {
                if (ref.is_string())
                    return ref.as<std::string>();
                if (ref.is_object() && ref.contains("$ref") && ref.at("$ref").is_object() &&
                    ref.at("$ref").contains("id"))
                    return ref.at("$ref").at("id").as<std::string>();
                return {};
            };
            const auto model_attachment = target_node.at("model");
            Json pose = Json::object({{"id", "default"}, {"label", "Default"}});
            if (model_attachment.contains("clips") && model_attachment.at("clips").is_array() &&
                !model_attachment.at("clips").empty()) {
                const auto& clip = model_attachment.at("clips")[0];
                if (clip.contains("clip"))
                    pose["clip"] = clip.at("clip");
                if (clip.contains("clipAsset"))
                    pose["clipAsset"] = bare_ref_id(clip.at("clipAsset"));
                if (clip.contains("loopMode"))
                    pose["loopMode"] = clip.at("loopMode");
            }
            Json profile = Json::object({{"id", "default"},
                                         {"label", "Capture"},
                                         {"kind", "model-3d"},
                                         {"asset", bare_ref_id(model_attachment.at("asset"))},
                                         {"defaultPoseId", "default"},
                                         {"autoMouthMask", true},
                                         {"poses", Json::array({std::move(pose)})}});
            if (model_attachment.contains("scene"))
                profile["scene"] = model_attachment.at("scene");
            if (model_attachment.contains("gaze"))
                profile["gaze"] = model_attachment.at("gaze");
            Json expr_profile = Json::object(
                {{"profileId", "default"}, {"fadeMs", 0}, {"mouthPolicy", "override"}});
            if (model_attachment.contains("expressionWeights"))
                expr_profile["expressionWeights"] = model_attachment.at("expressionWeights");
            if (model_attachment.contains("morphWeights"))
                expr_profile["morphWeights"] = model_attachment.at("morphWeights");
            if (model_attachment.contains("nodeVisibility"))
                expr_profile["nodeVisibility"] = model_attachment.at("nodeVisibility");
            std::map<std::string, std::string> aliases;
            const auto bind_vrm_expressions = [&](const auto& self, Json& segment,
                                                  const Json* forced_target) -> void {
                const auto& target =
                    forced_target
                        ? *forced_target
                        : (segment.contains("target") ? segment.at("target") : Json::null());
                if (segment.contains("property") &&
                    segment.at("property") == "characterExpression" &&
                    segment.contains("expression") && (target == "self" || target == node_path)) {
                    auto name = segment.at("expression").as<std::string>();
                    const auto alias = aliases
                                           .try_emplace(name, "motion-expression-" +
                                                                  std::to_string(aliases.size()))
                                           .first;
                    segment["expression"] = alias->second;
                }
                if (segment.contains("children")) {
                    auto& children = segment["children"];
                    if (segment.contains("targets") && children.size() == 1 &&
                        std::ranges::any_of(
                            segment.at("targets").array_range(),
                            [&](const auto& target) { return target == node_path; }))
                        self(self, children[0], &node_path);
                    else
                        for (auto& child : children.array_range())
                            self(self, child, nullptr);
                }
            };
            if (capture_track)
                bind_vrm_expressions(bind_vrm_expressions, (*capture_track)["root"], nullptr);
            if (stage_data.contains("motionTracks"))
                for (auto& track : stage_data["motionTracks"].array_range())
                    bind_vrm_expressions(bind_vrm_expressions, track["root"], nullptr);
            Json raw_character = Json::object(
                {{"id", char_id},
                 {"label", "Capture Speaker"},
                 {"data", Json::object(
                              {{"displayName", "Capture Speaker"},
                               {"defaults", Json::object({{"profileId", "default"},
                                                          {"expressionId", "default"}})},
                               {"profiles", Json::array({std::move(profile)})},
                               {"expressions",
                                Json::array({Json::object(
                                    {{"id", "default"},
                                     {"label", "Default"},
                                     {"profiles", Json::array({std::move(expr_profile)})}})})}})}});
            for (const auto& [name, id] : aliases)
                raw_character["data"]["expressions"].push_back(Json::object(
                    {{"id", id},
                     {"label", name},
                     {"profiles",
                      Json::array({Json::object({{"profileId", "default"},
                                                 {"expressionWeights", Json::object({{name, 1.}})},
                                                 {"mouthPolicy", "override"}})})}}));
            const auto validated =
                authoring::validate_character_source(json_access::dump(raw_character));
            if (!validated.accepted) {
                const auto message = validated.diagnostics.empty()
                                         ? "Could not synthesize ephemeral Character for speech "
                                           "capture."
                                         : validated.diagnostics.front().message;
                throw Failure(4, message);
            }
            auto char_record = json_access::parse(validated.effective_json).value();
            char_record["data"]["initialWorldState"] =
                Json::object({{"location", Json::object({{"kind", "unplaced"}})},
                              {"enabled", true},
                              {"visible", true}});
            project["characters"][char_id] = std::move(char_record);
            target_node.erase("model");
            if (!stage_data.contains("cast") || !stage_data.at("cast").is_array())
                stage_data["cast"] = Json::array();
            std::string cast_id = "capture-speaker";
            for (std::size_t suffix = 1; std::ranges::any_of(stage_data.at("cast").array_range(),
                                                             [&](const auto& item) {
                                                                 return item.is_object() &&
                                                                        item.contains("id") &&
                                                                        item.at("id") == cast_id;
                                                             });
                 ++suffix)
                cast_id = "capture-speaker-" + std::to_string(suffix);
            stage_data["cast"].push_back(Json::object(
                {{"id", cast_id},
                 {"node", node_path},
                 {"character", Json::object({{"$ref", Json::object({{"collection", "characters"},
                                                                    {"id", char_id}})}})},
                 {"condition", Json::object({{"kind", "always"}})},
                 {"profileId", "default"},
                 {"poseId", "default"},
                 {"expressionId", "default"},
                 {"visible", true}}));
            stage_cast_room = true;
            return char_id;
        };
        auto injected_motion_track = parse_capture_motion_track();
        if (standalone_model) {
            const auto& data = project.at("assets").at(options.id).at("data");
            if (data.at("kind") != "model")
                throw Failure(4, "Expected a Model Asset.");
            const auto prepared =
                prepare_pinned_model_asset(data, model_source_root, staging.revisions,
                                           "/assets/" + options.id, &model_cache_dir, false);
            const auto& model = prepared.model;
            std::uint32_t scene_index;
            if (options.model_scene) {
                if (options.model_source_revision != prepared.binding_source.source_revision)
                    throw Failure(5, "Model source changed; refresh the inspection.");
                if (*options.model_scene >= model.scenes.size())
                    throw Failure(4, "Model preview scene is out of range.",
                                  "model.scene_selection");
                scene_index = *options.model_scene;
            } else {
                const auto scene = core::resolve_model_scene(prepared.binding_source,
                                                             model.default_scene, std::nullopt);
                if (!scene)
                    throw Failure(4, "Model must have a unique or default scene.",
                                  "model.scene_selection");
                scene_index = scene.value();
            }
            if (!interactive && vrma_override.is_null() &&
                (options.explicit_time_ms || options.time_ms > 0) && !model_clip) {
                const auto& clips = prepared.binding_source.scenes[scene_index].clips;
                if (!clips.empty())
                    model_clip = clips.front();
            }
            if (model_clip) {
                const auto& clips = prepared.binding_source.scenes[scene_index].clips;
                if (*model_clip >= prepared.clips.size() ||
                    std::ranges::find(clips, *model_clip) == clips.end())
                    throw Failure(4, "Model Clip is outside the selected glTF scene.",
                                  "model.clip_unavailable");
            }
            const auto pose = core::evaluate_static_model_pose(
                model, core::prepared_model_geometry_bounds(model),
                {scene_index, std::nullopt, false, {}}, core::identity_matrix);
            if (!pose || !pose.value().world_bounds)
                throw Failure(4, "Model has no visible geometry.");
            const auto& bounds = *pose.value().world_bounds;
            const auto& a = bounds.min;
            const auto& b = bounds.max;
            const double radius = std::max(
                0.001,
                std::hypot(double(b[0]) - a[0], double(b[1]) - a[1], double(b[2]) - a[2]) / 2);
            const double distance = radius * 3 * std::max(1.0, double(height) / width);
            const std::array<double, 3> center{(a[0] + b[0]) / 2, (a[1] + b[1]) / 2,
                                               (a[2] + b[2]) / 2};
            auto target = center;
            auto position = center;
            position[2] += distance;
            double near_clip = distance / 100;
            double far_clip = distance * 3;
            double fov = 50;
            Json framing = Json::null();
            Json transform = Json::object();
            if (const auto& shot = options.capture_camera) {
                if (shot->position) {
                    std::ranges::copy(*shot->position, position.begin());
                    std::ranges::copy(shot->target, target.begin());
                    fov = shot->vertical_fov;
                    const auto focus_distance = std::hypot(
                        position[0] - target[0], position[1] - target[1], position[2] - target[2]);
                    near_clip = std::min(near_clip, std::max(0.00001, focus_distance / 100));
                    far_clip = std::max(radius,
                                        std::hypot(position[0] - center[0], position[1] - center[1],
                                                   position[2] - center[2])) +
                               radius * 3;
                    framing = Json::object({{"mode", "exact"}});
                } else {
                    if (shot->framing != "full" && shot->framing != "head")
                        throw Failure(4, "Invalid capture framing.");
                    double base_distance = distance;
                    if (shot->framing == "head") {
                        const auto head = solve_model_head_framing(
                            model, prepared.binding_source, scene_index, pose.value(), std::nullopt,
                            {1.0, 1.0, 1.0}, width, height);
                        target = head.target_model;
                        fov = head.fov_deg;
                        base_distance = head.distance;
                    }
                    const double offset = base_distance * (1 + double(shot->margin));
                    position = target;
                    // VRM faces +Z, so the avatar's left is +X.
                    if (shot->view == "left")
                        position[0] += offset;
                    else if (shot->view == "right")
                        position[0] -= offset;
                    else if (shot->view == "back")
                        position[2] -= offset;
                    else if (shot->view == "three-quarter") {
                        position[0] += offset / std::numbers::sqrt2;
                        position[2] += offset / std::numbers::sqrt2;
                    } else
                        position[2] += offset;
                    if (shot->framing == "head") {
                        near_clip = std::max(1e-5, offset / 100.0);
                        far_clip = std::max(offset * 4.0, offset + radius * 4.0);
                    } else {
                        far_clip = offset * 3;
                    }
                    framing = Json::object({{"mode", "automatic"},
                                            {"framing", shot->framing},
                                            {"view", shot->view},
                                            {"margin", shot->margin}});
                }
                if (far_clip > std::numeric_limits<float>::max())
                    throw Failure(4, "Capture camera is too far from the Model.");
                const auto dx = position[0] - target[0];
                const auto dy = position[1] - target[1];
                const auto dz = position[2] - target[2];
                constexpr double degrees = 180 / std::numbers::pi;
                // Preserve the document digest across JSON decoding, which normalizes signed zero.
                const auto pitch = dy == 0 ? 0 : -std::atan2(dy, std::hypot(dx, dz)) * degrees;
                const auto yaw = dx == 0 ? (dz < 0 ? 180 : 0) : std::atan2(dx, dz) * degrees;
                transform["rotationDeg"] = Json::array({pitch, yaw, 0});
            }
            const auto point = [](const std::array<double, 3>& p) {
                return Json::array({p[0], p[1], p[2]});
            };
            transform["position"] = point(position);
            const Json camera =
                Json::object({{"id", "camera"},
                              {"transform", transform},
                              {"camera", Json::object({{"projection", "perspective-3d"},
                                                       {"fovDeg", fov},
                                                       {"near", near_clip},
                                                       {"far", far_clip}})}});
            Json camera_sample = Json::object({{"position", point(position)},
                                               {"target", point(target)},
                                               {"verticalFovDeg", fov}});
            if (options.capture_camera) {
                camera_sample.merge(framing);
                camera_sample["rotationDeg"] = transform.at("rotationDeg");
                camera_sample["near"] = near_clip;
                camera_sample["far"] = far_clip;
            }
            model_sample =
                Json::object({{"assetId", options.id},
                              {"sourceRevision", prepared.binding_source.source_revision},
                              {"clip", vrma_sample},
                              {"camera", camera_sample}});
            if (options.capture_camera) {
                const auto wind = options.capture_wind.value_or(std::array<float, 3>{});
                model_sample["wind"] = Json::array({wind[0], wind[1], wind[2]});
                model_sample["expressions"] = options.expression_weights.is_null()
                                                  ? Json::object()
                                                  : options.expression_weights;
                model_sample["gazeTarget"] =
                    options.gaze_target ? Json(*options.gaze_target) : Json::null();
                for (const auto& [name, weight] : model_sample.at("expressions").object_range())
                    if (!model.vrm || !model.vrm->expressions.contains(name))
                        throw Failure(4, "Unknown VRM expression: " + std::string(name));
            }
            Json object_node = Json::object(
                {{"id", "object"},
                 {"model",
                  Json::object(
                      {{"asset", Json::object({{"$ref", Json::object({{"id", options.id}})}})}})}});
            if (!gaze_override.is_null())
                object_node["model"]["gaze"] = gaze_override;
            if (!vrma_override.is_null())
                object_node["model"]["clips"] = Json::array({vrma_override});
            if (!options.expression_weights.is_null())
                object_node["model"]["expressionWeights"] = options.expression_weights;
            if (!options.model_preview_inputs.is_null()) {
                if (!interactive || !options.model_scene ||
                    !options.model_preview_inputs.is_object())
                    throw Failure(4, "Model audition requires an interactive source-pinned scene.");
                auto& attachment = object_node.at("model");
                const auto& inputs = options.model_preview_inputs;
                for (const auto& [key, value] : inputs.object_range()) {
                    if (key == "morphWeights" || key == "nodeVisibility") {
                        if (!value.is_object() ||
                            value.size() > (key == "morphWeights" ? 8192u : 512u))
                            throw Failure(4, "Invalid Model audition override map.");
                        for (const auto& [selector, sample] : value.object_range())
                            if (selector.empty() || selector.size() > 1024 ||
                                (key == "nodeVisibility"
                                     ? !sample.is_bool()
                                     : !sample.is_number() || !std::isfinite(sample.as<double>()) ||
                                           sample.as<double>() < -4 || sample.as<double>() > 4))
                                throw Failure(4, "Invalid Model audition override.");
                        attachment[key] = value;
                    } else if (key == "layers") {
                        if (model_clip || !value.is_array() ||
                            value.size() > core::model_limits::clips)
                            throw Failure(
                                4, "Invalid Model audition layers or conflicting clip ordinal.");
                        attachment["clips"] = audition_initial_clips(value);
                    } else
                        throw Failure(4, "Unexpected Model audition input: " + key);
                }
            }
            const Json ambient = Json::object({{"id", "preview-hemisphere"},
                                               {"light", Json::object({{"kind", "hemisphere"},
                                                                       {"skyColor", "#ffffff"},
                                                                       {"groundColor", "#b0b0b0"},
                                                                       {"intensity", 0.35}})}});
            const Json key = Json::object(
                {{"id", "preview-key"},
                 {"transform", Json::object({{"rotationDeg", Json::array({-20, -30, 0})}})},
                 {"light",
                  Json::object(
                      {{"kind", "directional"}, {"color", "#ffffff"}, {"intensity", 0.65}})}});
            project["stages"][local_id] = Json::object(
                {{"id", local_id},
                 {"label", "Model capture"},
                 {"data",
                  Json::object({{"kind", "stage"},
                                {"space", "world-3d"},
                                {"nodes", Json::array({camera, object_node, ambient, key})}})}});
            if (options.capture_wind)
                project["stages"][local_id]["data"]["springWind"] = model_sample.at("wind");
            auto& model_stage = project["stages"][local_id]["data"];
            auto& synthetic_object = model_stage["nodes"][1];
            if (options.capture_speech) {
                capture_speech_target_character = synthesize_capture_character(
                    model_stage, Json::array({"object"}), synthetic_object,
                    injected_motion_track ? &*injected_motion_track : nullptr);
            }
            if (injected_motion_track) {
                append_inline_motion(model_stage, Json::array({"object"}), synthetic_object,
                                     std::move(*injected_motion_track));
                injected_motion_track.reset();
            }
        }
        if (options.subject == "stage") {
            auto& stage = project.at("stages").at(local_id).at("data");
            const auto find_node_in_tree = [](Json& nodes, const Json& path) -> Json* {
                Json* node = nullptr;
                auto* children = &nodes;
                for (std::size_t i = 0; i < path.size(); ++i) {
                    const auto& id = path[i];
                    auto found =
                        std::find_if(children->array_range().begin(), children->array_range().end(),
                                     [&](const auto& item) { return item.at("id") == id; });
                    if (found == children->array_range().end())
                        return nullptr;
                    node = &*found;
                    if (i + 1 < path.size()) {
                        if (!node->contains("children") || !node->at("children").is_array())
                            return nullptr;
                        children = &node->at("children");
                    }
                }
                return node;
            };
            const auto parse_target_address = [&](std::string_view spec) {
                Json instances = Json::array();
                while (spec.find("::") != spec.npos) {
                    const auto split = spec.find("::");
                    instances.push_back(split_node_path(spec.substr(0, split)));
                    spec.remove_prefix(split + 2);
                }
                return std::pair{std::move(instances), split_node_path(spec)};
            };
            struct Candidate {
                Json path;
                Json instances;
                std::optional<std::size_t> cast;
            };
            std::vector<Candidate> candidates;
            std::set<std::string> active_compositions;
            const auto visit = [&](const auto& self, const Json& nodes, Json path,
                                   Json instances) -> void {
                for (const auto& node : nodes.array_range()) {
                    auto current = path;
                    current.push_back(node.at("id"));
                    if (node.contains("model"))
                        candidates.push_back({current, instances, std::nullopt});
                    if (node.contains("composition")) {
                        const auto id =
                            node.at("composition").at("$ref").at("id").as<std::string>();
                        if (instances.size() >= core::max_stage_node_depth ||
                            !active_compositions.insert(id).second)
                            throw Failure(4, "Cyclic Composition in humanoid render target.");
                        auto nested = instances;
                        nested.push_back(current);
                        self(self, project.at("compositions").at(id).at("data").at("nodes"),
                             Json::array(), nested);
                        active_compositions.erase(id);
                    }
                    if (node.contains("children"))
                        self(self, node.at("children"), current, instances);
                }
            };
            const bool needs_humanoid_candidates =
                !gaze_override.is_null() || !vrma_override.is_null() || options.capture_speech ||
                injected_motion_track.has_value();
            if (needs_humanoid_candidates)
                visit(visit, stage.at("nodes"), Json::array(), Json::array());
            if (stage.contains("cast"))
                for (std::size_t i = 0; i < stage.at("cast").size(); ++i) {
                    const auto& cast = stage.at("cast")[i];
                    const auto id = cast.at("character").at("$ref").at("id").as<std::string>();
                    const auto definition =
                        effective_focused_authoring_record(project, "characters", id);
                    const auto& data = definition.at("data");
                    const auto profile = json_access::value_or(
                        cast, "profileId", data.at("defaults").at("profileId").as<std::string>());
                    if (std::ranges::any_of(
                            data.at("profiles").array_range(), [&](const auto& item) {
                                return item.at("id") == profile &&
                                       json_access::value_or(
                                           item, "kind", std::string("layered-2d")) == "model-3d";
                            })) {
                        stage_cast_room = !interactive;
                        candidates.push_back({cast.at("node"), Json::array(), i});
                    }
                }
            const bool needs_humanoid_target =
                !gaze_override.is_null() || !vrma_override.is_null() || options.capture_speech;
            std::optional<Candidate> matched_humanoid;
            if (needs_humanoid_target) {
                auto filtered = candidates;
                if (options.target_node) {
                    const auto [instances, terminal] = parse_target_address(*options.target_node);
                    std::erase_if(filtered, [&](const auto& candidate) {
                        return candidate.path != terminal || candidate.instances != instances;
                    });
                }
                if (filtered.size() != 1)
                    throw Failure(4, "Humanoid Stage override requires a unique Model or Character "
                                     "occurrence; specify --target-node.");
                matched_humanoid = filtered.front();
                const auto& candidate = *matched_humanoid;
                if (candidate.cast) {
                    auto& cast = stage.at("cast").at(*candidate.cast);
                    auto char_id = cast.at("character").at("$ref").at("id").as<std::string>();
                    if (!gaze_override.is_null() || !vrma_override.is_null()) {
                        auto private_id = char_id + "-focused-override";
                        while (project["characters"].contains(private_id))
                            private_id += "-preview";
                        auto record = project["characters"].at(char_id);
                        record["id"] = private_id;
                        project["characters"][private_id] = std::move(record);
                        cast["character"]["$ref"]["id"] = private_id;
                        const auto effective =
                            effective_focused_authoring_record(project, "characters", private_id);
                        const auto& data = effective.at("data");
                        const auto profile_id = json_access::value_or(
                            cast, "profileId",
                            data.at("defaults").at("profileId").as<std::string>());
                        const auto profile = std::find_if(
                            data.at("profiles").array_range().begin(),
                            data.at("profiles").array_range().end(),
                            [&](const auto& item) { return item.at("id") == profile_id; });
                        override_character(
                            private_id, profile_id,
                            json_access::value_or(cast, "poseId",
                                                  profile->at("defaultPoseId").as<std::string>()));
                        char_id = private_id;
                    }
                    if (options.capture_speech)
                        capture_speech_target_character = char_id;
                } else {
                    auto* nodes = &stage.at("nodes");
                    for (const auto& path : candidate.instances.array_range()) {
                        auto* instance = find_node_in_tree(*nodes, path);
                        if (!instance)
                            throw Failure(4, "Humanoid override target no longer exists.");
                        const auto id =
                            instance->at("composition").at("$ref").at("id").as<std::string>();
                        auto clone = id + "-focused-override";
                        while (project["compositions"].contains(clone))
                            clone += "-preview";
                        auto record = project["compositions"].at(id);
                        record["id"] = clone;
                        project["compositions"][clone] = std::move(record);
                        instance->at("composition")["$ref"]["id"] = clone;
                        nodes = &project.at("compositions").at(clone).at("data").at("nodes");
                    }
                    auto* target_node = find_node_in_tree(*nodes, candidate.path);
                    if (!target_node)
                        throw Failure(4, "Humanoid override target no longer exists.");
                    auto& attachment = target_node->at("model");
                    if (!gaze_override.is_null())
                        attachment["gaze"] = gaze_override;
                    if (!vrma_override.is_null())
                        attachment["clips"] = Json::array({vrma_override});
                    if (options.capture_speech) {
                        if (!candidate.instances.empty())
                            throw Failure(4, "Speech capture on a Composition-nested bare Model is "
                                             "not supported; mount a Character or top-level Model "
                                             "node.");
                        capture_speech_target_character = synthesize_capture_character(
                            stage, candidate.path, *target_node,
                            injected_motion_track ? &*injected_motion_track : nullptr);
                    }
                }
            }
            if (injected_motion_track) {
                const auto [has_self, has_path] = inspect_motion_targets(*injected_motion_track);
                Json target_instances = Json::array();
                Json target_path = Json::array();
                if (options.target_node) {
                    std::tie(target_instances, target_path) =
                        parse_target_address(*options.target_node);
                } else if (has_self) {
                    if (matched_humanoid) {
                        target_instances = matched_humanoid->instances;
                        target_path = matched_humanoid->path;
                    } else if (candidates.size() == 1) {
                        target_instances = candidates.front().instances;
                        target_path = candidates.front().path;
                    } else {
                        throw Failure(4,
                                      "A self-targeted --motion-track requires a unique Model or "
                                      "Character occurrence on the Stage; specify --target-node.");
                    }
                } else if (stage.contains("nodes") && stage.at("nodes").is_array() &&
                           !stage.at("nodes").empty()) {
                    target_path = Json::array({stage.at("nodes")[0].at("id")});
                } else {
                    throw Failure(4, "Stage has no nodes to bind --motion-track.");
                }
                if (has_path && !target_instances.empty())
                    throw Failure(4, "A path-targeted --motion-track cannot bind inside a "
                                     "Composition instance.");
                Json* owner_container = &stage;
                auto* nodes = &stage.at("nodes");
                for (const auto& path : target_instances.array_range()) {
                    auto* instance = find_node_in_tree(*nodes, path);
                    if (!instance || !instance->contains("composition"))
                        throw Failure(4, "Motion Track target node not found on Stage.");
                    const auto id =
                        instance->at("composition").at("$ref").at("id").as<std::string>();
                    auto clone = id + "-focused-motion";
                    while (project["compositions"].contains(clone))
                        clone += "-preview";
                    auto record = project["compositions"].at(id);
                    record["id"] = clone;
                    project["compositions"][clone] = std::move(record);
                    instance->at("composition")["$ref"]["id"] = clone;
                    owner_container = &project.at("compositions").at(clone).at("data");
                    nodes = &owner_container->at("nodes");
                }
                auto* binding_node = find_node_in_tree(*nodes, target_path);
                if (!binding_node)
                    throw Failure(4, "Motion Track target node not found on Stage.");
                append_inline_motion(*owner_container, target_path, *binding_node,
                                     std::move(*injected_motion_track));
                injected_motion_track.reset();
            }
            if (options.capture_stage_mode) {
                stage_sample =
                    Json::object({{"id", options.id},
                                  {"camera", options.camera ? Json(*options.camera) : Json::null()},
                                  {"locale", locale},
                                  {"targetNode",
                                   options.target_node ? Json(*options.target_node) : Json::null()},
                                  {"clip", vrma_sample},
                                  {"gazeTarget", options.gaze_target ? Json(*options.gaze_target)
                                                                     : Json::null()}});
            }
        }
        if (stage_cast_room) {
            // Stage-only previews otherwise omit semantic cast projection. Reuse the
            // same isolated static Room authority as render character.
            room = true;
            if (!project.contains("rooms") || !project.at("rooms").is_object())
                project["rooms"] = Json::object();
            if (!project.contains("scripts") || !project.at("scripts").is_object())
                project["scripts"] = Json::object();
            if (!project.contains("characters") || !project.at("characters").is_object())
                project["characters"] = Json::object();
            focused_room_id = "focused-stage-room";
            while (project["rooms"].contains(focused_room_id))
                focused_room_id += "-preview";
            std::string bootstrap = "stage-preview-bootstrap";
            while (project["scripts"].contains(bootstrap))
                bootstrap += "-preview";
            project["scripts"][bootstrap] = Json::object(
                {{"id", bootstrap},
                 {"label", "Stage preview bootstrap"},
                 {"data", Json::object({{"source", Json::object({{"kind", "inline-lua"},
                                                                 {"source", "return {}"}})}})}});
            project["bootstrapModule"] = Json::object(
                {{"$ref", Json::object({{"collection", "scripts"}, {"id", bootstrap}})}});
            Json lifecycle = Json::object({{"canEnter", Json::object({{"kind", "always"}})},
                                           {"canLeave", Json::object({{"kind", "always"}})}});
            for (const auto* field : {"beforeEnter", "afterEnter", "beforeLeave", "afterLeave",
                                      "onEnterRejected", "onLeaveRejected"})
                lifecycle[field] = Json::array();
            project["rooms"][focused_room_id] = Json::object(
                {{"id", focused_room_id},
                 {"label", "Stage preview"},
                 {"traits", Json::array()},
                 {"localProperties", Json::array()},
                 {"data",
                  Json::object(
                      {{"kind", "room"},
                       {"displayName", "Stage preview"},
                       {"description", Json::object({{"markup", "plain"},
                                                     {"source", Json::object({{"kind", "inline"},
                                                                              {"text", ""}})}})},
                       {"scriptHooks", Json::array()},
                       {"exits", Json::array()},
                       {"features", Json::array()},
                       {"lifecycle", lifecycle},
                       {"stages",
                        Json::array({Json::object(
                            {{"slotId", "preview"},
                             {"stage",
                              Json::object({{"$ref", Json::object({{"collection", "stages"},
                                                                   {"id", local_id}})}})}})})}})}});
            for (auto& entry : project["characters"].object_range())
                entry.value()["data"]["initialWorldState"] =
                    Json::object({{"location", Json::object({{"kind", "unplaced"}})},
                                  {"enabled", true},
                                  {"visible", true}});
            if (options.subject == "stage" && options.camera) {
                auto& stage = project.at("stages").at(local_id).at("data");
                std::string_view path = *options.camera;
                Json instances = Json::array();
                while (path.find("::") != path.npos) {
                    const auto split = path.find("::");
                    instances.push_back(split_node_path(path.substr(0, split)));
                    path.remove_prefix(split + 2);
                }
                const auto terminal = split_node_path(path);
                Json selected = Json::null();
                if (stage.contains("outputs")) {
                    for (const auto& output : stage.at("outputs").array_range()) {
                        const auto& address = output.at("camera");
                        if (address.at("terminal") != terminal ||
                            address.at("compositionInstances") != instances ||
                            output.at("target").at("kind") == "surface")
                            continue;
                        if (!selected.is_null())
                            throw Failure(4, "Ambiguous authored Stage camera output: " +
                                                 *options.camera);
                        selected = output;
                    }
                } else if (instances.empty() && terminal.size() == 1 &&
                           std::ranges::count_if(
                               stage.at("nodes").array_range(),
                               [](const auto& node) { return node.contains("camera"); }) == 1 &&
                           std::ranges::any_of(
                               stage.at("nodes").array_range(), [&](const auto& node) {
                                   return node.contains("camera") && node.at("id") == terminal[0];
                               })) {
                    selected =
                        Json::object({{"camera", Json::object({{"compositionInstances", instances},
                                                               {"terminal", terminal}})},
                                      {"target", Json::object({{"kind", "viewport"}})}});
                }
                if (selected.is_null() || selected.at("target").at("kind") != "viewport")
                    throw Failure(4,
                                  "No unique authored viewport camera output: " + *options.camera);
                stage["outputs"] = with_surface_outputs(stage, std::move(selected));
            }
        }
        auto presentation_project = project;
        if (room && (!interactive || character)) {
            // The pinned manifest already resolves localized assets to the
            // selected locale's bytes at their original logical paths.
            // Do not introduce dependencies on unselected locale variants.
            presentation_project["localization"]["assets"] = Json::object();
            presentation_project["localization"].erase("audioLocales");
            presentation_project["localization"]["defaultLocale"] = locale;
            for (auto& definition_entry :
                 presentation_project["localization"]["locales"].object_range())
                if (definition_entry.key() != locale)
                    definition_entry.value()["fontStack"] = Json::array();
            // The synthetic entrypoint satisfies the compiled Project shape
            // but is never executed by the detached worker.
            presentation_project["entrypoint"] =
                Json::object({{"kind", "room"}, {"id", focused_room_id}});
            // The detached Room worker projects only the selected Room's
            // authored Stage stack; it never starts a gameplay Session.
            // Session mounts are not part of the focused resource closure.
            presentation_project.erase("sessionStages");
            // A synthetic preview Room places no Interactables and shows no cursor,
            // and the closure omits the definitions and images that the
            // Project-wide instances and named cursors refer to.
            if (character || stage_cast_room) {
                presentation_project["interactableInstances"] = Json::object();
                auto& cursors = presentation_project["settings"]["cursors"];
                for (auto& target : cursors["defaults"].object_range())
                    target.value() = Json::object({{"kind", "system"}, {"cursor", "default"}});
                cursors["named"] = Json::array();
            }
            presentation_project["settings"]["titleScreen"]["titleImage"] = nullptr;
            presentation_project["settings"]["inventory"]["defaultLayout"] = nullptr;
            presentation_project["settings"]["interaction"]["defaultVerbMenuLayout"] = nullptr;
            for (auto& layout :
                 presentation_project["settings"]["ui"]["systemLayouts"].object_range())
                layout.value() = nullptr;
            presentation_project["prefetchHints"] = Json::object();
        }
        auto resources = lower_static_authoring_resources(presentation_project);
        const auto messages =
            lower_authoring_messages(presentation_project, !room || (interactive && !character));
        const auto layouts = lower_focused_layout_resources(presentation_project, messages);
        auto compiled_localization = lower_compiled_localization(presentation_project, messages);
        // The worker is a detached one-shot locale, not a running game.
        // Keep all locale definitions for MessageRealizer fallback, but
        // retain only the admitted active font stack.
        compiled_localization["defaultLocale"] = physical_locale;
        for (auto& definition : compiled_localization["locales"].array_range())
            if (definition.at("locale") != physical_locale)
                definition["fontStack"] = Json::array();
        // Focused documents mount the effective Room stacks, not archetype templates.
        std::optional<std::pair<std::string, std::uint32_t>> preview_scene;
        if (standalone_model && options.model_scene)
            preview_scene = std::pair{options.id, *options.model_scene};
        const auto pinned_model_lowerer = pinned_model_attachment_lowerer(
            project, model_source_root, staging.revisions, preview_scene, model_cache_dir);
        std::string audition_path;
        bool audition_found = false;
        if (!options.model_audition.is_null()) {
            const auto& audition = options.model_audition;
            const auto& path = audition.at("nodePath");
            if (!path.is_array() || path.empty() || path.size() > core::max_stage_node_depth)
                throw Failure(4, "Invalid Model audition occurrence path.");
            audition_path =
                std::string(composition ? "/compositions/" : "/stages/") + local_id + "/data/nodes";
            for (std::size_t i = 0; i < path.size(); ++i) {
                if (!path[i].is_string() || !core::StageNodeId::create(path[i].as<std::string>()))
                    throw Failure(4, "Invalid Model audition node ID.");
                audition_path += (i ? "/children/@" : "/@") + path[i].as<std::string>();
            }
            audition_path += "/model";
            if (!audition.at("assetId").is_string() || !audition.at("sourceRevision").is_string() ||
                (audition.contains("clip") && !audition.at("clip").is_string()) ||
                (audition.contains("clip") == audition.contains("layers")))
                throw Failure(4, "Invalid Model audition selectors.");
            const auto asset = audition.at("assetId").as<std::string>();
            const auto& assets = project.at("assets");
            if (!assets.contains(asset))
                throw Failure(4, "Model audition Asset is unavailable.");
            const auto prepared = prepare_pinned_model_asset(
                assets.at(asset).at("data"), model_source_root, staging.revisions, audition_path,
                &model_cache_dir, false);
            if (prepared.binding_source.source_revision !=
                audition.at("sourceRevision").as<std::string>())
                throw Failure(4, "Model audition source revision changed.");
        }
        Json model_preview_fades = Json::array();
        const ModelAttachmentLowerer model_lowerer = [&](const Json& attachment,
                                                         const std::string& path) {
            auto authored = attachment;
            if (!audition_path.empty() && path == audition_path) {
                if (attachment.at("asset").at("$ref").at("id") !=
                    options.model_audition.at("assetId"))
                    throw Failure(4, "Model audition occurrence changed.");
                if (options.model_audition.contains("layers"))
                    authored["clips"] =
                        audition_initial_clips(options.model_audition.at("layers"), true);
                else
                    authored["clips"] = Json::array({Json::object(
                        {{"clip", options.model_audition.at("clip")}, {"loopMode", "once"}})});
                audition_found = true;
            }
            // The normal pinned lowerer validates the selected clip against
            // this occurrence's subtree, locked root and excludedClips.
            auto lowered = pinned_model_lowerer(authored, path);
            // A source-revision-pinned ordinal is private to the synthetic
            // asset preview. It never enters an authored record or binding.
            if (standalone_model && model_clip &&
                path == "/stages/" + local_id + "/data/nodes/@object/model")
                lowered["clips"] =
                    Json::array({Json::object({{"clip", *model_clip}, {"loopMode", "once"}})});
            const Json* audition_layers = nullptr;
            if (standalone_model && options.model_preview_inputs.contains("layers") &&
                path == "/stages/" + local_id + "/data/nodes/@object/model")
                audition_layers = &options.model_preview_inputs.at("layers");
            else if (!audition_path.empty() && path == audition_path &&
                     options.model_audition.contains("layers"))
                audition_layers = &options.model_audition.at("layers");
            if (audition_layers) {
                const auto& layers = *audition_layers;
                const auto clips =
                    (lowered.contains("clips") ? lowered.at("clips") : Json(Json::array()));
                if (clips.size() != layers.size())
                    throw Failure(4, "Model audition layers were not fully resolved.");
                for (std::size_t i = 0; i < layers.size(); ++i)
                    model_preview_fades.push_back(
                        Json::object({{"layer", layers[i].at("layer")},
                                      {"clip", clips[i].at("clip")},
                                      {"fadeMs", json_access::value_or(layers[i], "fadeMs", 0u)}}));
            }
            return lowered;
        };
        auto spatial = lower_spatial_authoring_project(project, messages, false, model_lowerer,
                                                       &result.diagnostics);
        // Focused documents carry no gameplay state, so Property bindings show authored defaults.
        const auto default_property = [&](const Json& source) {
            const auto id = source.at("property").as<std::string>();
            return project.contains("variables") && project.at("variables").contains(id)
                       ? json_access::value_or(project.at("variables").at(id).at("data"), "value",
                                               Json(nullptr))
                       : Json(nullptr);
        };
        const auto resolve_inputs = [&](const auto& self, Json& nodes) -> void {
            for (auto& node : nodes.array_range()) {
                if (node.contains("inputs")) {
                    Json inputs = Json::object();
                    for (const auto& entry : node.at("inputs").object_range()) {
                        const auto& source = entry.value();
                        const bool bound = source.is_object() && source.contains("kind") &&
                                           source.at("kind") == "property";
                        auto value = bound ? default_property(source) : source;
                        if (!value.is_null())
                            inputs[entry.key()] = std::move(value);
                    }
                    node["inputs"] = std::move(inputs);
                }
                if (node.contains("children"))
                    self(self, node["children"]);
            }
        };
        if (spatial.contains("stages"))
            for (auto& stage : spatial["stages"].array_range()) {
                if (stage.contains("nodes"))
                    resolve_inputs(resolve_inputs, stage["nodes"]);
                if (!stage.contains("outputs"))
                    continue;
                for (auto& output : stage["outputs"].array_range()) {
                    if (!output.contains("postprocess"))
                        continue;
                    for (auto& pass : output["postprocess"].array_range()) {
                        Json parameters = Json::array();
                        for (auto parameter : pass.at("parameters").array_range()) {
                            const auto& source = parameter.at("source");
                            if (source.at("kind") == "property") {
                                const auto value = default_property(source);
                                if (value.is_null())
                                    continue;
                                parameter["source"] = Json::object(
                                    {{"kind", "literal"},
                                     {"value", Json::object({{"type", parameter.at("type")},
                                                             {"value", value}})}});
                            }
                            parameters.push_back(std::move(parameter));
                        }
                        pass["parameters"] = std::move(parameters);
                    }
                }
            }
        if (!audition_path.empty() && !audition_found)
            throw Failure(4, "Model audition target is outside the focused owner.");
        const auto controller_source_reader =
            pinned_controller_source_reader(staging.sources, staging.revisions);
        infer_stage_controller_resources(
            spatial, resources.at("scripts"), controller_source_reader,
            (project.contains("inputActions") ? project.at("inputActions") : Json(Json::object())),
            layouts);
        lower_controller_model_catalogs(resources["assets"], spatial, model_lowerer);
        Json room_model_catalog = Json::null();
        std::optional<FocusedRoomSemantics> room_semantics;
        if (room && interactive && !character) {
            room_semantics = lower_focused_room_semantics(project, options.id, locale);
            std::set<std::string> characters, assets;
            for (const auto& cast : room_semantics->world.at("cast").array_range())
                if (json_access::value_or(cast.at("visual"), "kind", std::string{}) == "model-3d")
                    characters.insert(cast.at("characterId").as<std::string>());
            if (!characters.empty()) {
                room_model_catalog =
                    Json::object({{"characters", Json::array()}, {"assets", Json::array()}});
                for (const auto& id : characters) {
                    auto definition = lower_focused_character_definition(project, messages, id);
                    for (const auto& profile : definition.at("profiles").array_range())
                        if (json_access::value_or(profile, "kind", std::string("")) == "model-3d")
                            assets.insert(profile.at("asset").at("id").as<std::string>());
                    room_model_catalog["characters"].push_back(std::move(definition));
                }
                for (auto& asset : resources["assets"].array_range()) {
                    const auto id = asset.at("id").as<std::string>();
                    if (!assets.contains(id))
                        continue;
                    if (!asset.contains("modelSpawn"))
                        asset["modelSpawn"] = model_lowerer(
                            Json::object(
                                {{"asset",
                                  Json::object({{"$ref", Json::object({{"collection", "assets"},
                                                                       {"id", id}})}})},
                                 {"_controllerSpawnCatalog", true}}),
                            "/assets/" + id + "/data");
                    room_model_catalog["assets"].push_back(asset);
                }
            }
        }
        const auto typed_catalog =
            core::editor::decode_focused_resource_catalog_text(json_access::dump(
                Json::object({{"assets", resources.at("assets")}, {"layouts", layouts}})));
        if (!typed_catalog)
            throw Failure(4, diagnostic_message(typed_catalog.error()));
        Json initial_room_project = Json::null();
        std::optional<FocusedRoomExecution> room_execution;
        std::optional<Json> room_lua_project;
        if (room && interactive && !character) {
            if (!messages.rewritten_sources.empty())
                room_lua_project = lower_focused_room_managed_lua(project, messages, locale);
            room_execution = lower_focused_room_execution(
                project, options.id, *room_semantics,
                [&](const std::string& path) {
                    if (!staging.revisions.contains(path))
                        throw Failure(4, "Unpinned focused Room source: " + path);
                    return read_bounded(checked_path(staging.sources, path),
                                        Limits{}.max_source_bytes, 4);
                },
                room_lua_project ? &*room_lua_project : nullptr);
            if (room_lua_project) {
                room_semantics =
                    lower_focused_room_semantics(*room_lua_project, options.id, locale);
            }
        } else if (room)
            initial_room_project = compile_native_compiled_project(
                presentation_project, &staging.revisions, controller_source_reader, model_lowerer);
        if (animation) {
            const auto& authored = project.at("animations").at(options.id).at("data");
            const auto motion =
                options.motion.value_or(authored.at("defaultMotionId").as<std::string>());
            if (std::ranges::none_of(authored.at("motions").array_range(),
                                     [&](const auto& item) { return item.at("id") == motion; }))
                throw Failure(4, "Unknown Animation motion: " + motion);
            // A detached Animation is a single ordinary Sprite on its authored canvas.
            spatial["stages"] = Json::array({Json::object(
                {{"id", options.id},
                 {"space", "canvas-2d"},
                 {"nodes",
                  Json::array(
                      {Json::object(
                           {{"id", "preview-camera"},
                            {"camera",
                             Json::object({{"projection", "canvas-2d"},
                                           {"referenceSize", Json::array({reference.at("width"),
                                                                          reference.at("height")})},
                                           {"parallaxReferenceDistance", 1000}})}}),
                       Json::object({{"id", "preview-sprite"},
                                     {"bounds", Json::object({{"x", 0},
                                                              {"y", 0},
                                                              {"width", reference.at("width")},
                                                              {"height", reference.at("height")}})},
                                     {"visual", Json::object({{"kind", "animation"},
                                                              {"animation",
                                                               Json::object({{"kind", "animation"},
                                                                             {"id", options.id}})},
                                                              {"motionId", motion},
                                                              {"playback", nullptr}})}})})}})});
        }
        if (text_style) {
            // A sample card is an ordinary Stage Text attachment. The selected
            // style and sample are not executable layout or dialogue content.
            const auto sample = options.sample_text.value_or(
                "The quick brown fox jumps over the lazy dog.\n0123456789");
            if (sample.size() > core::editor::FocusedEditorDocumentLimits{}.max_string_bytes)
                throw Failure(4, "Text Style sample exceeds the focused string limit.");
            const auto parsed =
                core::parse_rich_text(sample, {.static_text = !options.text_playback});
            if (!parsed.diagnostics.empty())
                throw Failure(4, diagnostic_message(parsed.diagnostics));
            // A detached sample may be changed after its working closure was
            // prepared. Never let an icon escape that pinned asset authority.
            for (const auto& run : parsed.runs) {
                if (!run.icon)
                    continue;
                const auto& id = run.icon->asset_id.text();
                const auto selected = snapshot.localized_assets.find(id);
                const auto& physical =
                    selected == snapshot.localized_assets.end() ? id : selected->second;
                const auto is_image = [&](const std::string& key) {
                    return project.contains("assets") && project.at("assets").contains(key) &&
                           json_access::value_or(project.at("assets").at(key).at("data"), "kind",
                                                 std::string{}) == "image";
                };
                if (!is_image(id) || !is_image(physical))
                    throw Failure(4, "Unadmitted focused Text Style icon Image Asset: " + id);
            }
            const double w = reference.at("width").as<double>();
            const double h = reference.at("height").as<double>();
            spatial["stages"] = Json::array({Json::object(
                {{"id", options.id},
                 {"space", "canvas-2d"},
                 {"nodes",
                  Json::array(
                      {Json::object(
                           {{"id", "preview-camera"},
                            {"camera", Json::object({{"projection", "canvas-2d"},
                                                     {"referenceSize", Json::array({w, h})},
                                                     {"parallaxReferenceDistance", 1000}})}}),
                       Json::object(
                           {{"id", "preview-text"},
                            {"text",
                             Json::object(
                                 {{"style", options.id},
                                  {"content",
                                   Json::object({{"markup", "active-text"},
                                                 {"source", Json::object({{"kind", "inline"},
                                                                          {"text", sample}})}})},
                                  {"bounds", Json::object({{"x", w * 0.1},
                                                           {"y", h * 0.25},
                                                           {"width", w * 0.8},
                                                           {"height", h * 0.5}})},
                                  {"alignment", "center"}})}})})}})});
        }
        const auto dialogue_text_stage =
            room && dialogue_speech
                ? (options.id == "speech-text" ? "speech-text-overlay" : "speech-text")
                : options.id;
        if (dialogue_speech) {
            const auto& source = dialogue_text.at("source");
            const auto& ids = presentation_project.at("localization").at("structuredMessageIds");
            const auto stable = json_access::value_or(
                ids, dialogue_text_path,
                authoring::native_localization_structured_message_id(dialogue_text_path));
            if (source.at("kind") == "lua-expression") {
                dialogue_text["source"] = Json::object({{"kind", "inline"}, {"text", ""}});
            } else if (source.at("kind") != "inline" || messages.ids.contains(stable)) {
                dialogue_text = lower_authoring_text(presentation_project, messages, dialogue_text,
                                                     dialogue_text_path);
                const auto message = dialogue_text.at("source").at("id");
                for (auto& catalog : compiled_localization.at("catalogs").array_range())
                    for (auto& entry : catalog.at("entries").array_range()) {
                        if (entry.at("messageId") != message || !entry.contains("arguments"))
                            continue;
                        entry["value"] = entry.contains("pattern")
                                             ? std::string{}
                                             : core::authored_message_preview_text(
                                                   entry.at("value").as<std::string>());
                        entry.erase("arguments");
                        entry.erase("pattern");
                    }
            } else {
                const auto literal = source.at("text").as<std::string>();
                if (core::message_has_arguments(literal))
                    dialogue_text["source"]["text"] = core::authored_message_preview_text(literal);
            }
            const double w = reference.at("width").as<double>();
            const double h = reference.at("height").as<double>();
            if (!spatial.contains("stages"))
                spatial["stages"] = Json::array();
            spatial["stages"].push_back(Json::object(
                {{"id", dialogue_text_stage},
                 {"space", "canvas-2d"},
                 {"nodes",
                  Json::array(
                      {Json::object(
                           {{"id", "preview-camera"},
                            {"camera", Json::object({{"projection", "canvas-2d"},
                                                     {"referenceSize", Json::array({w, h})}})}}),
                       Json::object(
                           {{"id", "preview-text"},
                            {"text",
                             Json::object(
                                 {{"content", dialogue_text},
                                  {"bounds",
                                   Json::object({{"x", w * 0.1},
                                                 {"y", h * (character ? 0.75 : 0.25)},
                                                 {"width", w * 0.8},
                                                 {"height", h * (character ? 0.25 : 0.5)}})},
                                  {"alignment", "center"}})}})})}}));
        }
        Json effective_materials = Json::object();
        const authoring::AuthoringRecordResolver resolve =
            [&](std::string_view family, std::string_view id) -> std::optional<std::string> {
            const auto* found = json_access::member(project, family);
            if (!found || !found->contains(id))
                return std::nullopt;
            return json_access::dump(found->at(std::string(id)));
        };
        const auto authored_materials =
            (project.contains("materials") ? project.at("materials") : Json(Json::object()));
        for (const auto& [id, record] : authored_materials.object_range()) {
            const auto material = authoring::resolve_material(id, json_access::dump(record),
                                                              resolve, staging.sources);
            if (!material.accepted)
                throw Failure(4, "Cannot resolve focused Material: " + id);
            effective_materials[id] = json_access::parse(material.effective_json).value();
        }
        const auto material_role =
            material_preview ? effective_materials.at(options.id).at("role") : Json(nullptr);
        if (material_role == "simulation") {
            const Json camera = Json::object(
                {{"id", "preview-camera"},
                 {"camera", Json::object({{"projection", "canvas-2d"},
                                          {"referenceSize", Json::array({width, height})},
                                          {"parallaxReferenceDistance", 1000}})}});
            const auto& material = effective_materials.at(options.id);
            const bool custom_fragment = material.at("customFragment").as<bool>();
            const Json application = Json::object(
                {{"material", Json::object({{"kind", "material"}, {"id", options.id}})},
                 {"parameters", Json::array()},
                 {"textures", Json::array()}});
            const Json surface = Json::object(
                {{"id", "preview-simulation"},
                 {"simulationSurface",
                  Json::object({{"material", application},
                                {"resolution", Json::object({{"width", 256}, {"height", 256}})},
                                {"attachmentCount", custom_fragment ? 4 : 1},
                                {"prewarmSteps", options.material_prewarm.value_or(0)}})}});
            spatial["stages"] =
                Json::array({Json::object({{"id", options.id},
                                           {"space", "canvas-2d"},
                                           {"nodes", Json::array({camera, surface})}})});
        } else if (material_role == "particle-process" || material_role == "particle-draw") {
            const bool process = material_role == "particle-process";
            const std::string companion_preset =
                process ? "particle-draw-standard" : "particle-process-standard";
            std::string companion_id = "preview-" + companion_preset;
            while (effective_materials.contains(companion_id) ||
                   authored_materials.contains(companion_id))
                companion_id += "-x";
            const Json companion_record = Json::object(
                {{"id", companion_id},
                 {"label", "Preview Companion"},
                 {"data", Json::object({{"base", Json::object({{"kind", "preset"},
                                                               {"preset", companion_preset}})},
                                        {"parameters", Json::object()},
                                        {"textures", Json::object()}})}});
            const auto companion = authoring::resolve_material(
                companion_id, json_access::dump(companion_record), resolve, staging.sources);
            if (!companion.accepted)
                throw Failure(4, "Cannot resolve preview companion Material: " + companion_preset);
            if (!project.contains("materials"))
                project["materials"] = Json::object();
            project["materials"][companion_id] = companion_record;
            effective_materials[companion_id] =
                json_access::parse(companion.effective_json).value();
            const Json camera = Json::object(
                {{"id", "preview-camera"},
                 {"camera", Json::object({{"projection", "canvas-2d"},
                                          {"referenceSize", Json::array({width, height})},
                                          {"parallaxReferenceDistance", 1000}})}});
            const auto app = [](const std::string& id) {
                return Json::object({{"material", Json::object({{"kind", "material"}, {"id", id}})},
                                     {"parameters", Json::array()},
                                     {"textures", Json::array()}});
            };
            const Json emitter = Json::object(
                {{"id", "preview-particles"},
                 {"transform",
                  Json::object({{"position", Json::array({width * 0.5, height * 0.5, 0})}})},
                 {"particleEmitter",
                  Json::object({{"processMaterial", app(process ? options.id : companion_id)},
                                {"drawMaterial", app(process ? companion_id : options.id)},
                                {"maxParticles", 256},
                                {"rate", 60},
                                {"prewarmSteps", options.material_prewarm.value_or(0)}})}});
            spatial["stages"] =
                Json::array({Json::object({{"id", options.id},
                                           {"space", "canvas-2d"},
                                           {"nodes", Json::array({camera, emitter})}})});
        } else if (material_preview) {
            if (material_role != "engine-3d" || options.material_prewarm)
                throw Failure(4, "Material preview requires Engine3D, Simulation or Particle; "
                                 "prewarm requires Simulation or Particle.");
            const bool cube = options.material_shape == "cube";
            const double distance = 4.0 * std::max(1.0, double(height) / width);
            const Json camera = Json::object(
                {{"id", "preview-camera"},
                 {"transform", Json::object({{"position", Json::array({0, 0, distance})}})},
                 {"camera", Json::object({{"projection", "perspective-3d"},
                                          {"fovDeg", 40},
                                          {"near", 0.05},
                                          {"far", distance + 10}})}});
            const Json mesh = Json::object(
                {{"id", "preview-mesh"},
                 {"transform", Json::object({{"rotationDeg", cube ? Json::array({20, -30, 0})
                                                                  : Json::array({0, 0, 0})}})},
                 {"mesh",
                  Json::object({{"primitive", cube ? "box" : "plane"},
                                {"size", Json::array({1.8, 1.8, 1.8})},
                                {"castShadows", false},
                                {"materialApplication",
                                 Json::object({{"material", Json::object({{"kind", "material"},
                                                                          {"id", options.id}})},
                                               {"parameters", Json::array()},
                                               {"textures", Json::array()}})}})}});
            const Json ambient = Json::object({{"id", "preview-hemisphere"},
                                               {"light", Json::object({{"kind", "hemisphere"},
                                                                       {"skyColor", "#b8d0ff"},
                                                                       {"groundColor", "#38322e"},
                                                                       {"intensity", 0.65}})}});
            const Json key = Json::object(
                {{"id", "preview-key"},
                 {"transform", Json::object({{"rotationDeg", Json::array({-35, -45, 0})}})},
                 {"light",
                  Json::object(
                      {{"kind", "directional"}, {"color", "#fff6e8"}, {"intensity", 1.8}})}});
            const Json rim = Json::object(
                {{"id", "preview-rim"},
                 {"transform", Json::object({{"rotationDeg", Json::array({-20, 135, 0})}})},
                 {"light",
                  Json::object(
                      {{"kind", "directional"}, {"color", "#d5e3ff"}, {"intensity", 0.8}})}});
            spatial["stages"] = Json::array(
                {Json::object({{"id", options.id},
                               {"space", "world-3d"},
                               {"toneMapping", "aces"},
                               {"nodes", Json::array({camera, mesh, ambient, key, rim})}})});
        }
        auto materials = native_runtime_material_metadata(project, effective_materials);
        check_cancelled(cancelled);
        try {
            // Reuse the established content-addressed shader cache. Its
            // project:/ inputs are exclusively read from the pinned copy.
            const auto cache = checked_path(root, ".noveltea/cache");
            const auto output = checked_path(root, ".noveltea/build");
            prepare_native_shader_metadata(materials, project, effective_materials,
                                           staging.revisions, staging.sources, cache, output,
                                           {options.shader_variant}, cancelled);
        } catch (const std::exception& error) {
            throw Failure(6, error.what());
        }
        for (auto& shader_entry : materials.at("shaders").object_range()) {
            const auto& id = shader_entry.key();
            auto& shader = shader_entry.value();
            for (auto& value_entry : shader.at("stages").object_range()) {
                const auto& stage = value_entry.key();
                auto& binary = value_entry.value().at("compiled").at(options.shader_variant);
                const auto logical = binary.at("runtimePath").as<std::string>();
                if (logical.starts_with("system:/"))
                    continue;
                if (!logical.starts_with("project:/"))
                    throw Failure(4, "Unexpected focused Shader binary path.");
                const auto relative = logical.substr(9);
                const auto bytes = read_bounded(checked_path(root, ".noveltea/build/" + relative),
                                                Limits{}.max_resource_bytes, 6);
                if (Json(digest(bytes)) != binary.at("byteHash") ||
                    Json(bytes.size()) != binary.at("byteSize"))
                    throw Failure(6, "Focused Shader binary digest mismatch.");
                // Different authored Material interfaces may share identical
                // compiler binaries. The preview manifest requires distinct
                // logical paths for distinct shader identities.
                const auto staged_path = staging.resource_paths.contains(relative)
                                             ? "shaders/focused/" + digest(id).substr(7) + "/" +
                                                   fs::path(relative).filename().generic_string()
                                             : relative;
                binary["runtimePath"] = "project:/" + staged_path;
                staging.stage_resource(
                    staged_path, bytes,
                    Json::object({{"resourceId",
                                   "shader:" + id + ":" + stage + ":" + options.shader_variant},
                                  {"sourceKind", "shader-compiled-output"},
                                  {"kind", "shader-binary"},
                                  {"shaderId", id},
                                  {"shaderStage", stage},
                                  {"shaderVariant", options.shader_variant}}));
            }
        }
        const Json environment = Json::object(
            {{"profile",
              Json::object(
                  {{"name", profile_name},
                   {"nativeResolution", Json::object({{"width", width}, {"height", height}})},
                   {"scalePolicy", Json::object({{"ui", "inherit"}, {"text", "inherit"}})}})},
             {"project", Json::object({{"referenceResolution", reference},
                                       {"worldRasterPolicy", display.at("worldRasterPolicy")},
                                       {"barColor", display.at("barColor")},
                                       {"accessibility", settings.at("accessibility")}})}});
        std::map<std::string, std::string> asset_paths;
        std::map<std::string, core::AssetId> image_paths;
        core::CompositionAssetKinds kinds;
        for (const auto& asset : typed_catalog.value().assets) {
            const auto& id = asset.id;
            const auto& path = asset.path;
            asset_paths.emplace(id.text(), path);
            kinds.emplace(id, asset.kind);
            if (asset.kind == core::compiled::AssetKind::Image) {
                image_paths.emplace("project:/" + path, id);
                for (const auto& alias : asset.aliases)
                    image_paths.emplace("alias:" + alias, id);
            }
        }
        for (auto& material_entry : materials.at("materials").object_range())
            for (auto& texture_entry : material_entry.value().at("textures").object_range()) {
                auto& texture = texture_entry.value();
                if (!texture.contains("source"))
                    continue;
                const auto source = texture.at("source").as<std::string>();
                const auto image = image_paths.find(source);
                if (image == image_paths.end())
                    throw Failure(4, "Unadmitted focused Material texture: " + source);
                texture["source"] = "project:/" + asset_paths.at(image->second.text());
            }
        Json cursors = Json::object({{"defaultCursor", "none"},
                                     {"pointerCursor", "none"},
                                     {"hotspotCursor", "none"},
                                     {"named", Json::array()}});
        if (interactive && !character && (room || !layouts.empty())) {
            const auto& authored = settings.at("cursors");
            const auto& defaults = authored.at("defaults");
            const auto cursor_name = [](const Json& target) -> std::string {
                if (target.at("kind") == "system")
                    return target.at("cursor").as<std::string>();
                if (target.at("kind") == "named")
                    return target.at("id").as<std::string>();
                return "none";
            };
            cursors["defaultCursor"] = cursor_name(defaults.at("default"));
            cursors["pointerCursor"] = cursor_name(defaults.at("pointer"));
            cursors["hotspotCursor"] = defaults.at("hotspot").at("kind") == "inherit"
                                           ? cursors.at("pointerCursor")
                                           : Json(cursor_name(defaults.at("hotspot")));
            for (const auto& cursor : authored.at("named").array_range()) {
                const auto id = cursor.at("image").at("$ref").at("id").as<std::string>();
                const auto& asset = project.at("assets").at(id).at("data");
                if (asset.at("kind") != "image" || !asset.contains("imageMetadata") ||
                    asset.at("imageMetadata").is_null())
                    throw Failure(4, "Focused cursor Image Asset is invalid: " + id);
                const auto& metadata = asset.at("imageMetadata");
                cursors["named"].push_back(
                    Json::object({{"id", cursor.at("id")},
                                  {"logicalPath", "project:/" + asset_paths.at(id)},
                                  {"width", metadata.at("width")},
                                  {"height", metadata.at("height")},
                                  {"hotspotX", cursor.at("hotspotX")},
                                  {"hotspotY", cursor.at("hotspotY")}}));
            }
        }
        Json layout_documents = Json::array();
        const auto source_component = [&](const Json& source) -> Json {
            if (source.at("kind") == "inline")
                return source;
            const auto id = source.at("asset").at("id").as<std::string>();
            return Json::object(
                {{"kind", "asset"}, {"logicalPath", "project:/" + asset_paths.at(id)}});
        };
        std::set<std::string> script_paths;
        std::map<std::string, std::string> named_sources;
        if (pseudo)
            for (const auto& [_, message] : localization.at("messages").object_range())
                if (message.at("kind") == "named")
                    named_sources.emplace(message.at("key").as<std::string>(),
                                          message.at("source").as<std::string>());
        for (const auto& layout : layouts.array_range()) {
            const auto id = layout.at("id").as<std::string>();
            auto rml = source_component(layout.at("rml"));
            const auto& authored = project.at("layouts").at(id).at("data");
            // Live Layouts execute authored source, not the compiled message-ID
            // rewrite used by the isolated static runtime.
            if (interactive && rml.at("kind") == "inline") {
                const auto text = authored.at("rml").at("sourceText").as<std::string>();
                rml["text"] =
                    pseudo ? authoring::pseudo_localize_rml_messages(text, named_sources) : text;
            }
            std::string inline_id = id;
            for (auto& character : inline_id)
                if (!((character >= 'a' && character <= 'z') ||
                      (character >= 'A' && character <= 'Z') ||
                      (character >= '0' && character <= '9') || character == '_' ||
                      character == '-'))
                    character = '_';
            auto source_url = json_access::value_or(
                rml, "logicalPath", "project:/__noveltea_inline_layout_" + inline_id + ".rml");
            const auto companion_base = "records/layouts/" + id + "/layout.";
            if (!interactive && !rml.contains("logicalPath") &&
                staging.revisions.contains(companion_base + "rml"))
                source_url = "project:/" + companion_base + "rml";
            // The compiled Layout carries inline companion text, but authored RML
            // can also link to its admitted sibling stylesheet. Preserve the
            // canonical relative URL and pin that file in the private mount.
            const auto companion_rcss = companion_base + "rcss";
            if (!interactive && staging.revisions.contains(companion_rcss) &&
                !staging.resource_paths.contains(companion_rcss)) {
                staging.stage_resource_from_staged_source(
                    companion_rcss, companion_rcss,
                    Json::object({{"resourceId", "source:" + companion_rcss},
                                  {"sourceKind", "project-source"},
                                  {"kind", "rcss"}}),
                    Limits{}.max_source_bytes);
            }
            auto layout_environment = environment;
            layout_environment["profile"]["scalePolicy"] = layout.at("scalePolicy");
            const auto& mount = layout.at("mount");
            const auto fragment = layout.at("kind") == "fragment";
            layout_documents.push_back(Json::object(
                {{"schema", "noveltea.layout-preview"},
                 {"contentMode", "layout"},
                 {"layoutId", id},
                 {"layoutKind", layout.at("kind")},
                 {"templateId", fragment ? Json("layout-fragment-host-v1") : Json(nullptr)},
                 {"sourceUrl", source_url},
                 {"defaultParent", mount.at("defaultParent")},
                 {"scopedStyles", mount.at("scopedStyles")},
                 {"script", layout.at("script")},
                 {"rml", std::move(rml)},
                 {"rcss", source_component(layout.at("rcss"))},
                 {"lua", interactive
                             ? Json(Json::object({{"kind", "inline"},
                                                  {"text", authored.at("lua").at("sourceText")}}))
                             : source_component(layout.at("lua"))},
                 {"scalePolicy", layout.at("scalePolicy")},
                 {"contract", layout.contains("contract")
                                  ? layout.at("contract")
                                  : Json(Json::object({{"inputs", Json::array()},
                                                       {"signals", Json::array()},
                                                       {"state", nullptr},
                                                       {"hud", nullptr},
                                                       {"feeds", Json::array()}}))},
                 {"sampleState", interactive ? authored.at("sampleState") : Json(Json::object())},
                 {"environment", std::move(layout_environment)},
                 {"cursors", cursors},
                 {"shaderMaterials", materials}}));
            for (const auto& script : layout.at("dependencies").at("scripts").array_range()) {
                const auto logical = script.as<std::string>();
                if (!logical.starts_with("project:/"))
                    throw Failure(4, "Invalid focused Layout script path.");
                script_paths.insert(logical.substr(9));
            }
        }
        for (const auto& script : resources.at("scripts").array_range()) {
            const auto& source = script.at("source");
            if (source.at("kind") == "project-file") {
                const auto logical = source.at("path").as<std::string>();
                if (!logical.starts_with("project:/"))
                    throw Failure(4, "Invalid focused Script path.");
                script_paths.insert(logical.substr(9));
            }
        }
        for (const auto& path : script_paths) {
            if (!staging.revisions.contains(path))
                throw Failure(4, "Unpinned focused Layout script: " + path);
            staging.stage_resource_from_staged_source(
                path, path,
                Json::object({{"resourceId", "source:" + path},
                              {"sourceKind", "project-source"},
                              {"kind", "lua"}}),
                Limits{}.max_source_bytes);
        }
        Json focused_mounts =
            Json::array({Json::object({{"slotId", local_id}, {"stageId", local_id}})});
        if (options.room_context) {
            const auto& context = *options.room_context;
            const Json* declared = nullptr;
            if (!snapshot.inline_stage_origin && spatial.contains("roomStageMounts") &&
                spatial.at("roomStageMounts").contains(context.room))
                declared = &spatial.at("roomStageMounts").at(context.room);
            bool found = false;
            if (declared)
                for (const auto& mount : declared->array_range()) {
                    const auto slot = mount.at("slotId").as<std::string>();
                    auto stage = mount.at("stage").at("id").as<std::string>();
                    if (slot == context.slot) {
                        found = stage == options.id;
                        focused_mounts[0]["contextSlotId"] = slot;
                        continue;
                    }
                    // A Room-owned inline Stage takes a plain ID in this detached document.
                    if (stage.starts_with("room:"))
                        for (auto& entry : spatial.at("stages").array_range())
                            if (entry.at("id") == stage) {
                                stage = "context-" + slot;
                                entry["id"] = stage;
                                break;
                            }
                    focused_mounts.push_back(Json::object({{"slotId", "context-" + slot},
                                                           {"stageId", stage},
                                                           {"contextSlotId", slot}}));
                }
            if (!found)
                throw Failure(4, "The selected Room does not mount this Stage in slot " +
                                     context.slot + ".");
        }
        if (spatial.contains("stages")) {
            auto& stages = spatial.at("stages");
            for (auto it = stages.array_range().begin(); it != stages.array_range().end();) {
                const auto id = it->at("id").as<std::string>();
                if (id.starts_with("archetype:") || (!room && id.starts_with("room:")))
                    it = stages.erase(it);
                else
                    ++it;
            }
        }
        Json data = Json::object(
            {{"schema", "noveltea.stage-preview"},
             {"environment", environment},
             {"stages", (spatial.contains("stages") ? spatial.at("stages") : Json(Json::array()))},
             {"compositions", (spatial.contains("compositions") ? spatial.at("compositions")
                                                                : Json(Json::array()))},
             {"motionTracks", (spatial.contains("motionTracks") ? spatial.at("motionTracks")
                                                                : Json(Json::array()))},
             {"mounts", std::move(focused_mounts)},
             {"animations", resources.at("animations")},
             {"layouts", std::move(layout_documents)},
             {"shaderMaterials", materials},
             {"sampleTimeMs", options.time_ms},
             {"localization", std::move(compiled_localization)}});
        if (snapshot.inline_stage_origin && !stage_cast_room)
            data["inlineStageRoom"] = snapshot.inline_stage_origin->room;
        if (standalone_model && !options.model_preview_inputs.is_null())
            data["previewInputs"] = Json::object({{"modelLayers", std::move(model_preview_fades)}});
        else if (!audition_path.empty() && options.model_audition.contains("layers"))
            data["previewInputs"] =
                Json::object({{"modelLayers", std::move(model_preview_fades)},
                              {"modelTarget", options.model_audition.at("nodePath")}});
        if (options.spring_bone_preview && !character)
            data["previewInputs"]["springBonePreview"] = *options.spring_bone_preview;
        if (project.contains("typography"))
            data["typography"] = lower_typography(project.at("typography"));
        if ((text_style && interactive && options.text_playback) || dialogue_speech)
            data["textStylePlayback"] = true;
        if (!options.hotspot_focus.is_null() &&
            !options.hotspot_focus.at("selectedRegion").is_null())
            data["hotspotFocus"] =
                Json::object({{"nodePath", options.hotspot_focus.at("nodePath")},
                              {"regionId", options.hotspot_focus.at("selectedRegion")}});
        // Live execution resources are only projected for interactive spatial
        // documents which can actually mount Controllers. The
        // static CLI wire and neutral no-controller previews remain unchanged.
        const auto contains_controller = [](const auto& self, const Json& value) -> bool {
            if (value.is_object() && value.contains("controller"))
                return true;
            if (value.is_array()) {
                for (const auto& child : value.array_range())
                    if (self(self, child))
                        return true;
            } else if (value.is_object()) {
                for (const auto& entry : value.object_range())
                    if (self(self, entry.value()))
                        return true;
            }
            return false;
        };
        const bool controller_preview =
            interactive && !character && !standalone_layout && !animation && !text_style &&
            options.hotspot_focus.is_null() && contains_controller(contains_controller, spatial);
        if (controller_preview) {
            const auto queries = lower_focused_controller_queries(
                controller_query_project.empty() ? project : controller_query_project);
            Json cursor_names = Json::array();
            for (const auto& cursor : settings.at("cursors").at("named").array_range())
                cursor_names.push_back(cursor.at("id"));
            auto material_interfaces = lower_focused_material_interfaces(presentation_project);
            for (auto& interface : material_interfaces.array_range()) {
                const auto id = interface.at("id").as<std::string>();
                if (interface.at("role") != "engine-3d" || !materials.at("materials").contains(id))
                    continue;
                const auto& shader = materials.at("shaders").at(
                    materials.at("materials").at(id).at("shader").as<std::string>());
                interface["modelTextureChannels"] = Json::array();
                for (const auto channel : core::model_texture_channels) {
                    const std::string name(core::model_texture_channel_name(channel));
                    if (shader.at("samplers").contains("s_" + name))
                        interface["modelTextureChannels"].push_back(name);
                }
            }
            data["controllerResources"] =
                Json::object({{"assets", resources.at("assets")},
                              {"scripts", resources.at("scripts")},
                              {"layouts", layouts},
                              {"materialInterfaces", std::move(material_interfaces)},
                              {"variables", queries.at("variables")},
                              {"definitions", queries.at("definitions")},
                              {"properties", queries.at("properties")},
                              {"interactableLocations", queries.at("interactableLocations")},
                              {"characterLocations", queries.at("characterLocations")},
                              {"namedCursors", std::move(cursor_names)}});
            if (project.contains("inputActions"))
                data["controllerResources"]["inputActions"] = project.at("inputActions");
        }
        if (interactive) {
            // Non-text spatial previews keep their existing compact payload.
            const auto contains_text = [](const auto& self, const Json& value) -> bool {
                if (value.is_object() && value.contains("text") && value.at("text").is_object() &&
                    value.at("text").contains("content"))
                    return true;
                if (value.is_array()) {
                    for (const auto& child : value.array_range())
                        if (self(self, child))
                            return true;
                } else if (value.is_object()) {
                    for (const auto& entry : value.object_range())
                        if (self(self, entry.value()))
                            return true;
                }
                return false;
            };
            if (!controller_preview && !contains_text(contains_text, spatial)) {
                data.erase("localization");
                data.erase("typography");
            }
            data["sampleTimeMs"] = options.editor_sample_time_ms
                                       ? Json(*options.editor_sample_time_ms)
                                       : Json(nullptr);
        }
        if (composition) {
            data["schema"] = "noveltea.composition-preview";
            if (!controller_preview)
                data.erase("stages");
            data.erase("mounts");
            Json inputs = Json::object();
            for (const auto& [name, value] : options.inputs.object_range())
                inputs[name] = lower_spatial_composition_value(value);
            data["compositionContext"] = Json::object({{"compositionId", options.id},
                                                       {"space", options.space},
                                                       {"inputs", std::move(inputs)}});
        }
        if (standalone_layout || room)
            data["mounts"] = Json::array();
        if (room && spatial.contains("roomStageMounts") &&
            spatial.at("roomStageMounts").contains(focused_room_id)) {
            if (!dialogue_speech)
                data["roomStageMounts"] = spatial.at("roomStageMounts");
            for (const auto& mount :
                 spatial.at("roomStageMounts").at(focused_room_id).array_range())
                data["mounts"].push_back(Json::object(
                    {{"slotId", mount.at("slotId")}, {"stageId", mount.at("stage").at("id")}}));
        }
        if (room && dialogue_speech)
            data["mounts"].push_back(
                Json::object({{"slotId", "speech-text"}, {"stageId", dialogue_text_stage}}));
        const bool room_stack = standalone_layout || (room && !dialogue_speech);
        auto typed = core::editor::decode_editor_stage_preview_document_text(
            json_access::dump(data), {}, composition, room_stack);
        if (!typed)
            throw Failure(4, diagnostic_message(typed.error()));
        const auto* focused_stage =
            !composition && !standalone_layout && !room
                ? core::resolve_focused_stage_identity(*typed.value().definitions, options.id)
                : nullptr;
        if (!composition && !standalone_layout && !room && !focused_stage)
            throw Failure(4, "Focused Stage identity is not present in the prepared definitions.");
        const auto focused_stage_id =
            focused_stage ? std::optional{focused_stage->id} : std::nullopt;
        if (options.camera && !stage_cast_room) {
            const auto& stage = *focused_stage;
            const auto address_path = [](const core::StageNodeAddress& address) {
                std::string path;
                const auto append = [&](const core::StageNodePath& segment) {
                    for (const auto& node : segment)
                        path += "/" + node.text();
                };
                for (const auto& segment : address.composition_instances) {
                    append(segment);
                    path += "::";
                }
                append(address.terminal);
                return path;
            };
            const auto selected_path =
                options.camera->starts_with("/") ? *options.camera : "/" + *options.camera;
            std::optional<std::size_t> selected;
            for (std::size_t index = 0; index < stage.outputs.size(); ++index) {
                if (address_path(stage.outputs[index].camera) != selected_path ||
                    !std::holds_alternative<core::ViewportOutput>(stage.outputs[index].target))
                    continue;
                if (selected)
                    throw Failure(4, "Ambiguous authored Stage camera output: " + *options.camera);
                selected = index;
            }
            if (!selected)
                throw Failure(4, "No unique authored viewport camera output: " + *options.camera);
            auto& stage_wires = data.at("stages");
            const auto wire =
                std::find_if(stage_wires.array_range().begin(), stage_wires.array_range().end(),
                             [&](const auto& candidate) {
                                 // Inline Stage decoding qualifies its identity with the Room,
                                 // but the source wire retains the local authored identity.
                                 return candidate.at("id") == local_id;
                             });
            if (wire == stage_wires.array_range().end())
                throw Failure(4, "Focused Stage wire is not present in the prepared definitions.");
            auto& stage_wire = *wire;
            if (stage_wire.contains("outputs")) {
                const auto output = stage_wire.at("outputs").at(*selected);
                stage_wire["outputs"] = with_surface_outputs(stage_wire, output);
            } else {
                // Canonical decoder supplied the single direct default Camera.
                const auto& camera = stage.outputs[*selected].camera;
                Json terminal = Json::array();
                for (const auto& node : camera.terminal)
                    terminal.push_back(node.text());
                stage_wire["outputs"] = Json::array(
                    {Json::object({{"camera", Json::object({{"compositionInstances", Json::array()},
                                                            {"terminal", terminal}})},
                                   {"target", Json::object({{"kind", "viewport"}})}})});
            }
            typed =
                core::editor::decode_editor_stage_preview_document_text(json_access::dump(data));
            if (!typed)
                throw Failure(4, diagnostic_message(typed.error()));
        }
        auto catalog = core::compiled_feature_resources(
            typed_catalog.value().assets, typed.value().animations, typed_catalog.value().layouts,
            typed.value().controllers
                ? std::span<const core::compiled::MaterialInterfaceResource>{typed.value()
                                                                                 .controllers
                                                                                 ->catalog
                                                                                 .materials}
                : std::span<const core::compiled::MaterialInterfaceResource>{},
            typed.value().typography.value_or(core::compiled::Typography{}));
        // Preserve the authored Asset identity and logical path (including
        // RML/CSS literal references), but read the selected locale's pinned
        // physical bytes and image sampling policy.
        auto media_project = project;
        Json audio_to_prepare = Json::array();
        std::map<std::string, std::string> audio_resource_paths;
        if (media_project.contains("localization") && media_project.at("localization").is_object())
            media_project["localization"]["assets"] = Json::object();
        std::set<core::AssetId> explicit_region_masks;
        std::set<core::AssetId> indexed_region_masks;
        const auto collect_masks = [&](const auto& self,
                                       const std::vector<core::StageNode>& nodes) -> void {
            for (const auto& node : nodes) {
                for (const auto& attachment : node.attachments) {
                    if (const auto* region = std::get_if<core::InputRegion>(&attachment);
                        region && region->alpha_mask) {
                        if (region->uses_explicit_mask_coverage())
                            explicit_region_masks.insert(*region->alpha_mask);
                        if (region->mask_mode == core::InputMaskMode::Indexed)
                            indexed_region_masks.insert(*region->alpha_mask);
                    }
                    if (const auto* surface = std::get_if<core::DropSurface>(&attachment))
                        std::visit(
                            [&](const auto& geometry) {
                                using T = std::decay_t<decltype(geometry)>;
                                if constexpr (std::is_same_v<T, core::CanvasDropRegion>) {
                                    if (geometry.region.mask)
                                        explicit_region_masks.insert(*geometry.region.mask);
                                    if (geometry.depth)
                                        explicit_region_masks.insert(geometry.depth->image);
                                } else if constexpr (std::is_same_v<T, core::WorldDropPlane>) {
                                    if (geometry.region.mask)
                                        explicit_region_masks.insert(*geometry.region.mask);
                                }
                            },
                            surface->geometry);
                }
                self(self, node.children);
            }
        };
        for (const auto& [_, stage] : typed.value().definitions->stages)
            collect_masks(collect_masks, stage.nodes);
        for (const auto& [_, composition] : typed.value().definitions->compositions)
            collect_masks(collect_masks, composition.nodes);
        for (const auto& asset : resources.at("assets").array_range()) {
            check_cancelled(cancelled);
            const auto id = checked_id<core::AssetId>(asset.at("id").as<std::string>());
            const auto kind = kinds.at(id);
            const auto path = asset.at("path").as<std::string>();
            const auto selected = snapshot.localized_assets.find(id.text());
            const auto selected_id =
                selected == snapshot.localized_assets.end() ? id.text() : selected->second;
            const auto& physical_asset = project.at("assets").at(selected_id).at("data");
            if (indexed_region_masks.contains(id) &&
                (json_access::value_or(project.at("assets").at(id.text()).at("data"), "sampling",
                                       std::string("linear")) != "nearest" ||
                 json_access::value_or(physical_asset, "sampling", std::string("linear")) !=
                     "nearest"))
                throw Failure(4,
                              "Indexed Input Region mask requires Nearest sampling: " + id.text(),
                              "spatial.indexed_mask_requires_nearest");
            const auto physical_path = physical_asset.at("source").at("path").as<std::string>();
            if (physical_asset.at("kind") != asset.at("kind") ||
                !staging.revisions.contains(physical_path))
                throw Failure(4, "Unpinned focused Asset: " + id.text());
            if (kind == core::compiled::AssetKind::Video) {
                media_project["assets"][id.text()]["data"]["source"] = physical_asset.at("source");
                continue;
            }
            Json entry = Json::object({{"resourceId", "asset:" + id.text()},
                                       {"sourceKind", "authoring-asset"},
                                       {"assetId", id.text()},
                                       {"kind", asset.at("kind")}});
            if (kind == core::compiled::AssetKind::Model) {
                const auto cache_key = focused_model_cache_key(id.text(), physical_asset,
                                                               physical_path, staging.revisions);
                if (cache_key &&
                    try_stage_cached_model_files(model_cache_dir, *cache_key, id.text(), path,
                                                 entry, staging, cancelled))
                    continue;
                const auto prepared = prepare_pinned_model_asset(
                    physical_asset, model_source_root, staging.revisions,
                    "/assets/" + id.text() + "/data", &model_cache_dir, true);
                const auto files = authoring::prepare_model_files(id.text(), prepared);
                if (!files)
                    throw Failure(4, files.error().message, files.error().code);
                if (cache_key)
                    write_cached_model_files(model_cache_dir, *cache_key, files.value());
                for (const auto& file : files.value()) {
                    check_cancelled(cancelled);
                    const std::string_view bytes(reinterpret_cast<const char*>(file.bytes.data()),
                                                 file.bytes.size());
                    if (file.path == path) {
                        staging.stage_resource(file.path, bytes, entry);
                    } else {
                        const auto filename = fs::path(file.path).filename().generic_string();
                        staging.stage_resource(
                            file.path, bytes,
                            Json::object(
                                {{"resourceId", "model-image:" + id.text() + ":" + filename},
                                 {"sourceKind", "prepared-model-image"},
                                 {"assetId", id.text()},
                                 {"kind", "model-image"}}));
                    }
                }
                continue;
            }
            if (kind == core::compiled::AssetKind::Image) {
                entry["sampling"] =
                    json_access::value_or(physical_asset, "sampling", std::string("linear"));
                entry["retainAlphaCoverage"] = true;
                if (explicit_region_masks.contains(id))
                    entry["retainRegionMaskCoverage"] = true;
            }
            if (interactive && kind == core::compiled::AssetKind::Audio &&
                requires_prepared_audio(physical_path)) {
                media_project["assets"][id.text()]["data"]["source"] = physical_asset.at("source");
                audio_resource_paths.emplace(id.text(), path);
                audio_to_prepare.push_back(
                    Json::object({{"assetId", id.text()},
                                  {"kind", "audio"},
                                  {"packagePath", std::string(prepared_audio_package_prefix) +
                                                      id.text() + ".flac"}}));
                continue;
            }
            staging.stage_resource_from_staged_source(path, physical_path, std::move(entry));
        }
        for (const auto& [id, material] : materials.at("materials").object_range()) {
            auto& dependencies = catalog[checked_id<core::MaterialId>(id)];
            for (const auto& [_, texture] : material.at("textures").object_range()) {
                if (!texture.contains("source"))
                    continue;
                const auto source = texture.at("source").as<std::string>();
                const auto image = image_paths.find(source);
                if (image == image_paths.end())
                    throw Failure(4, "Unadmitted focused Material texture: " + source);
                dependencies.emplace_back(image->second);
            }
        }
        std::vector<core::CompositionOverrideRoot> override_roots;
        if (composition) {
            const auto& context = *typed.value().composition_context;
            for (const auto& [name, value] : context.inputs)
                override_roots.push_back({context.composition, name, value});
        }
        std::vector<core::FeatureDependency> room_roots;
        std::vector<core::FeatureDependency> extra_resource_roots;
        if (room && !(interactive && !character)) {
            room_roots = room_visual_roots(initial_room_project, focused_room_id);
            for (const auto& dep : room_roots)
                if (std::holds_alternative<core::AnimationId>(dep))
                    extra_resource_roots.push_back(dep);
        }
        const auto graph = core::FeatureContractGraph::compile(
            *typed.value().definitions, catalog, {}, override_roots, &kinds, {},
            extra_resource_roots, {}, {}, {},
            typed.value().localization ? &*typed.value().localization : nullptr,
            core::compiled_model_ozz_resources(typed_catalog.value().assets), {},
            core::compiled_model_vrm_resources(
                typed_catalog.value().assets,
                typed.value().controllers
                    ? std::span<const core::compiled::MaterialInterfaceResource>{typed.value()
                                                                                     .controllers
                                                                                     ->catalog
                                                                                     .materials}
                    : std::span<const core::compiled::MaterialInterfaceResource>{}));
        if (!graph)
            throw Failure(4, diagnostic_message(graph.error()));
        core::append_diagnostics(result.diagnostics,
                                 core::hidden_binding_diagnostics(*typed.value().definitions));
        core::append_diagnostics(result.diagnostics,
                                 graph.value().shadow_caster_diagnostics(
                                     custom_shadow_vertex_materials(effective_materials)));
        std::set<std::string> focused_asset_ids;
        if (!standalone_layout && !room) {
            std::vector<core::FeatureDependency> roots{
                composition ? core::FeatureDependency{checked_id<core::CompositionId>(options.id)}
                            : core::FeatureDependency{focused_stage_id.value()}};
            if (options.room_context)
                for (std::size_t i = 1; i < typed.value().mounts.size(); ++i)
                    roots.emplace_back(typed.value().mounts[i].stage);
            const auto closure = graph.value().runtime_demand(roots);
            if (!closure)
                throw Failure(4, diagnostic_message(closure.error()));
            for (const auto& resource : closure.value().resources)
                if (const auto* id = std::get_if<core::AssetId>(&resource))
                    focused_asset_ids.insert(id->text());
        }
        if (room) {
            std::vector<core::FeatureDependency> roots;
            if (interactive && !character) {
                for (const auto& mount : data.at("mounts").array_range()) {
                    const auto id = mount.at("stageId").as<std::string>();
                    const auto stage =
                        core::resolve_focused_stage_identity(*typed.value().definitions, id);
                    if (!stage)
                        throw Failure(4, "Missing focused Room Stage.");
                    roots.emplace_back(stage->id);
                }
            } else {
                roots = std::move(room_roots);
            }
            if (dialogue_speech)
                roots.emplace_back(checked_id<core::StageId>(dialogue_text_stage));
            const auto closure = graph.value().runtime_demand(roots);
            if (!closure)
                throw Failure(4, diagnostic_message(closure.error()));
            std::set<std::string> animations;
            // The spatial FeatureContractGraph declares Stage/Composition
            // roots only. Implicit Canvas Room visuals are a separate typed
            // Room contract, not synthetic Stage dependencies. Retain their
            // already-admitted Animation resources alongside the Stage closure.
            if (interactive && !character)
                animations = room_semantics->animation_ids;
            for (const auto& resource : closure.value().resources)
                if (const auto* id = std::get_if<core::AnimationId>(&resource))
                    animations.insert(id->text());
                else if (const auto* asset = std::get_if<core::AssetId>(&resource))
                    focused_asset_ids.insert(asset->text());
            auto& catalog_animations = data.at("animations");
            if (interactive && !character)
                for (const auto& id : room_semantics->animation_ids)
                    if (std::ranges::none_of(
                            catalog_animations.array_range(),
                            [&](const auto& animation) { return animation.at("id") == id; }))
                        throw Failure(4, "Missing focused Room Animation: " + id);
            for (auto it = catalog_animations.array_range().begin();
                 it != catalog_animations.array_range().end();)
                if (!animations.contains(it->at("id").as<std::string>()))
                    it = catalog_animations.erase(it);
                else
                    ++it;
            if (media_project.contains("animations")) {
                for (auto it = media_project["animations"].object_range().begin();
                     it != media_project["animations"].object_range().end();)
                    if (!animations.contains(it->key()))
                        it = media_project["animations"].erase(it);
                    else
                        ++it;
            }
        }

        // Only the private focused projection changes. Keep the authored motion,
        // canvas and node IDs in the validated graph and in the working Project.
        std::set<std::string> staged;
        const auto stage_placeholder = [&](const std::string& id) {
            const auto status = options.video_placeholders.find(id);
            if (!interactive || status == options.video_placeholders.end())
                return false;
            if (staged.insert(id).second) {
                const bool failed = status->second == "failed";
                if (!failed && status->second != "pending")
                    throw Failure(4, "Invalid focused video status.");
                staging.stage_resource("assets/.focused-video/" + id + ".png",
                                       video_placeholder_png(failed),
                                       Json::object({{"resourceId", "asset:" + id},
                                                     {"sourceKind", "authoring-asset"},
                                                     {"kind", "image"},
                                                     {"assetId", id},
                                                     {"sampling", "linear"},
                                                     {"retainAlphaCoverage", true}}));
            }
            return true;
        };
        if (interactive && (options.subject == "stage" || composition) &&
            !options.video_placeholders.empty()) {
            for (auto& animation_entry : data.at("animations").array_range()) {
                auto& authored = media_project.at("animations")
                                     .at(animation_entry.at("id").as<std::string>())
                                     .at("data")
                                     .at("motions");
                for (auto& motion : animation_entry.at("motions").array_range()) {
                    if (motion.at("kind") != "video")
                        continue;
                    const auto id = motion.at("video").at("id").as<std::string>();
                    if (!stage_placeholder(id))
                        continue;
                    const auto original = std::find_if(
                        authored.array_range().begin(), authored.array_range().end(),
                        [&](const auto& item) { return item.at("id") == motion.at("id"); });
                    if (original == authored.array_range().end())
                        throw Failure(4, "Missing focused video motion.");
                    authored.erase(original);
                    motion = Json::object(
                        {{"id", motion.at("id")},
                         {"kind", "sprite-sequence"},
                         {"markers", Json::array()},
                         {"frames", Json::array({Json::object(
                                        {{"image", motion.at("video")}, {"durationMs", 1000}})})}});
                }
            }
        }

        // Project selected direct visuals to placeholders while their media is pending.
        // Ready pictures are admitted by asset identity and share the preparation cache.
        std::set<std::string> direct_seen;
        std::set<std::string> audible_seen;
        const auto project_direct = [&](const auto& self, Json& nodes) -> void {
            for (auto& node : nodes.array_range()) {
                if (node.contains("children"))
                    self(self, node.at("children"));
                if (!node.contains("visual"))
                    continue;
                auto& visual = node.at("visual");
                if (!visual.is_object() || visual.at("kind") != "video")
                    continue;
                const auto id = visual.at("video").at("id").as<std::string>();
                if (!focused_asset_ids.contains(id))
                    continue;
                if (stage_placeholder(id))
                    visual = Json::object({{"kind", "image"}, {"image", visual.at("video")}});
                else {
                    direct_seen.insert(id);
                    if (interactive && visual.contains("audio"))
                        audible_seen.insert(id);
                }
                if (visual.is_object() && visual.contains("transparency") &&
                    visual.at("transparency").is_object() &&
                    json_access::value_or(visual.at("transparency"), "mode", std::string{}) ==
                        "external-mask" &&
                    visual.at("transparency").contains("mask") &&
                    visual.at("transparency").at("mask").is_object() &&
                    visual.at("transparency").at("mask").contains("id")) {
                    const auto mask_id =
                        visual.at("transparency").at("mask").at("id").as<std::string>();
                    if (focused_asset_ids.contains(mask_id) &&
                        media_project.at("assets").contains(mask_id) &&
                        media_project.at("assets").at(mask_id).at("data").at("kind") == "video")
                        direct_seen.insert(mask_id);
                }
            }
        };
        for (const auto* family : {"stages", "compositions"})
            if (data.contains(family) && data.at(family).is_array())
                for (auto& record : data.at(family).array_range())
                    if (record.contains("nodes"))
                        project_direct(project_direct, record.at("nodes"));

        // The authored graph is validated before its video motions are
        // projected onto the existing focused preview's private stream
        // transport. This is the same encoded VP9/alpha representation
        // consumed by package playback and the editor presenter.
        Json media = Json::object(
            {{"fileEntries", std::move(audio_to_prepare)},
             {"packageOptions",
              Json::object({{"fileEntries", Json::array()}, {"textEntries", Json::array()}})},
             {"manifestPreview", Json::object({{"entryCount", 0}, {"assetCount", 0}})},
             {"diagnostics", Json::array()}});
        std::vector<PreparedMediaLease> media_leases;
        try {
            MediaPreparationOptions media_options;
            media_options.focused_direct_videos.assign(direct_seen.begin(), direct_seen.end());
            media_options.focused_audible_videos.assign(audible_seen.begin(), audible_seen.end());
            media_options.ffmpeg_threads = resolve_background_ffmpeg_threads();
            prepare_native_runtime_media(media, media_project, staging.revisions, media_source_root,
                                         cancelled, root, {}, private_dir, std::nullopt,
                                         &media_leases, resolve_working_video_height(),
                                         media_options);
        } catch (const MediaPreparationError& error) {
            const auto code = error.kind == MediaFailureKind::InvalidContent ? 4
                              : error.kind == MediaFailureKind::SourceDrift  ? 5
                                                                             : 6;
            const auto diag_code =
                error.kind == MediaFailureKind::Cancelled ? "media.preparation.cancelled"
                : error.kind == MediaFailureKind::Timeout ? "media.preparation.timeout"
                : error.kind == MediaFailureKind::DiagnosticOverflow
                    ? "media.preparation.diagnostic_overflow"
                : error.kind == MediaFailureKind::OutputSizeLimit
                    ? "media.preparation.output_size_limit"
                    : "focused.preparation.failed";
            core::Diagnostic diagnostic{diag_code, error.what()};
            diagnostic.severity = core::ErrorSeverity::Error;
            result.exit_code = code;
            result.diagnostics.push_back(std::move(diagnostic));
            return result;
        } catch (const std::exception& error) {
            throw Failure(6, error.what());
        }
        for (const auto& item : media.at("diagnostics").array_range()) {
            core::Diagnostic warning{item.at("code").as<std::string>(),
                                     item.at("message").as<std::string>()};
            warning.severity = core::ErrorSeverity::Warning;
            result.diagnostics.push_back(std::move(warning));
        }
        for (const auto& file : media.at("fileEntries").array_range()) {
            if (file.at("kind") != "prepared-audio")
                continue;
            const auto id = file.at("assetId").as<std::string>();
            const auto src = fs::path(file.at("source").as<std::string>());
            const auto relative = src.lexically_relative(root);
            if (relative.empty() || *relative.begin() == "..")
                throw Failure(6, "Prepared audio cache escaped the Project root.");
            const auto path = checked_path(root, relative.generic_string());
            std::error_code size_error;
            const auto size = fs::file_size(path, size_error);
            if (size_error || size == 0 || size > Limits{}.max_resource_bytes)
                throw Failure(6, "Prepared audio cache file size is invalid.");
            staging.stage_resource_from_file(audio_resource_paths.at(id), path,
                                             static_cast<std::size_t>(size),
                                             file.at("expectedSha256").as<std::string>(),
                                             Json::object({{"resourceId", "asset:" + id},
                                                           {"sourceKind", "authoring-asset"},
                                                           {"assetId", id},
                                                           {"kind", "audio"}}));
        }
        std::map<std::string, std::pair<std::string, std::string>> staged_media;
        Json prepared_videos = Json::array();
        for (const auto& manifest : media.at("packageOptions").at("textEntries").array_range()) {
            const auto prepared = json_access::parse(manifest.at("text").as<std::string>()).value();
            for (const auto& entry : prepared.at("videos").array_range()) {
                const auto asset_id = entry.at("assetId").as<std::string>();
                const auto key = entry.at("contentHash").as<std::string>();
                const auto stream_id = "prepared-video-" + key.substr(0, 16) + "-stream";
                const auto& video = entry.at("browserVideo");
                const auto stage_media = [&](const std::string& package_path, const std::string& id,
                                             const std::string& kind, const Json& width,
                                             const Json& height) {
                    const auto found = std::find_if(
                        media.at("fileEntries").array_range().begin(),
                        media.at("fileEntries").array_range().end(), [&](const auto& file) {
                            return file.at("packagePath") == Json(package_path);
                        });
                    if (found == media.at("fileEntries").array_range().end())
                        throw Failure(6, "Prepared media file entry is missing.");
                    const auto path = fs::path(found->at("source").template as<std::string>());
                    const auto relative = path.lexically_relative(root);
                    if (relative.empty() || *relative.begin() == "..")
                        throw Failure(6, "Prepared media cache escaped the Project root.");
                    const auto relative_key = relative.generic_string();
                    const auto expected_hash =
                        found->at("expectedSha256").template as<std::string>();
                    if (const auto existing = staged_media.find(relative_key);
                        existing != staged_media.end()) {
                        if (existing->second.first != id ||
                            existing->second.second != expected_hash)
                            throw Failure(6, "Conflicting shared prepared media identity.");
                        return;
                    }
                    const auto staged_path = checked_path(root, relative_key);
                    std::error_code size_error;
                    const auto file_size = fs::file_size(staged_path, size_error);
                    if (size_error || file_size == 0 || file_size > Limits{}.max_resource_bytes)
                        throw Failure(6, "Prepared media cache file size is invalid.");
                    Json resource = Json::object({{"resourceId", "asset:" + id},
                                                  {"sourceKind", "prepared-media"},
                                                  {"assetId", id},
                                                  {"kind", kind}});
                    if (kind != "audio") {
                        resource["sampling"] = "linear";
                        resource["width"] = width;
                        resource["height"] = height;
                    }
                    staging.stage_resource_from_file(relative_key, staged_path,
                                                     static_cast<std::size_t>(file_size),
                                                     expected_hash, std::move(resource));
                    staged_media.emplace(relative_key, std::make_pair(id, expected_hash));
                };
                stage_media(video.at("path").as<std::string>(), stream_id, "video",
                            video.at("width"), video.at("height"));
                Json focused_video = Json::object({{"assetId", asset_id},
                                                   {"contentHash", key},
                                                   {"streamAssetId", stream_id},
                                                   {"width", video.at("width")},
                                                   {"height", video.at("height")},
                                                   {"samples", entry.at("samples")}});
                if (entry.contains("alphaWebp")) {
                    const auto& alpha = entry.at("alphaWebp");
                    const auto alpha_hash = alpha.at("contentHash").as<std::string>();
                    const auto alpha_id = "prepared-video-" + alpha_hash.substr(0, 16) + "-alpha";
                    stage_media(alpha.at("path").as<std::string>(), alpha_id, "video-alpha",
                                alpha.at("width"), alpha.at("height"));
                    focused_video["alpha"] = Json::object({{"contentHash", alpha_hash},
                                                           {"assetId", alpha_id},
                                                           {"width", alpha.at("width")},
                                                           {"height", alpha.at("height")}});
                }
                if (entry.contains("maskAlphaWebp")) {
                    const auto& mask = entry.at("maskAlphaWebp");
                    const auto mask_hash = mask.at("contentHash").as<std::string>();
                    const auto mask_id = "prepared-video-" + mask_hash.substr(0, 16) + "-alpha";
                    stage_media(mask.at("path").as<std::string>(), mask_id, "video-alpha",
                                mask.at("width"), mask.at("height"));
                    focused_video["maskAlpha"] = Json::object({{"contentHash", mask_hash},
                                                               {"assetId", mask_id},
                                                               {"width", mask.at("width")},
                                                               {"height", mask.at("height")}});
                }
                if (interactive && entry.contains("cinematicAudio")) {
                    const auto& audio = entry.at("cinematicAudio");
                    focused_video["audio"] = Json::null();
                    if (!audio.is_null()) {
                        const auto hash = audio.at("contentHash").as<std::string>();
                        const auto id = "prepared-video-" + hash + "-audio";
                        stage_media(audio.at("path").as<std::string>(), id, "audio", Json::null(),
                                    Json::null());
                        focused_video["audio"] =
                            Json::object({{"contentHash", hash},
                                          {"assetId", id},
                                          {"durationMs", audio.at("durationMs")}});
                    }
                }
                prepared_videos.push_back(std::move(focused_video));
            }
        }
        if (!prepared_videos.empty())
            data["preparedVideos"] = std::move(prepared_videos);
        auto projected = core::editor::decode_editor_stage_preview_document_text(
            json_access::dump(data), {}, composition, room_stack);
        if (!projected)
            throw Failure(4, diagnostic_message(projected.error()));

        if (standalone_layout) {
            const auto& documents = data.at("layouts");
            const auto selected =
                std::find_if(documents.array_range().begin(), documents.array_range().end(),
                             [&](const auto& item) { return item.at("layoutId") == options.id; });
            if (selected == documents.array_range().end())
                throw Failure(4, "Focused Layout is absent from the typed document.");
            auto layout = *selected;
            if (!interactive) {
                layout["localization"] = data.at("localization");
                if (data.contains("typography"))
                    layout["typography"] = data.at("typography");
                layout["sampleTimeMs"] = options.time_ms;
            }
            auto decoded = core::editor::decode_editor_preview_document_text(
                "layout-preview", json_access::dump(layout));
            if (!decoded)
                throw Failure(4, diagnostic_message(decoded.error()));
            data = std::move(layout);
        }
        if (character && interactive) {
            // A detached, inert compiled Character catalog supplies semantic
            // selection and model spawn bindings; no authored Lua is run.
            data.erase("roomStageMounts");
            data["previewInputs"] = Json::object(
                {{"character",
                  Json::object(
                      {{"characterId", character_id},
                       {"project", std::move(initial_room_project)},
                       {"gestureId", options.character_gesture ? Json(*options.character_gesture)
                                                               : Json(nullptr)},
                       {"speechPreviewLevel", options.character_speech_preview
                                                  ? Json(*options.character_speech_preview)
                                                  : Json(nullptr)}})}});
            if (options.spring_bone_preview)
                data["previewInputs"]["springBonePreview"] = *options.spring_bone_preview;
            const auto decoded =
                core::editor::decode_editor_stage_preview_document_text(json_access::dump(data));
            if (!decoded)
                throw Failure(4, diagnostic_message(decoded.error()));
        } else if (room && interactive) {
            auto& semantics = *room_semantics;
            auto& execution = *room_execution;
            for (const auto& animation : data.at("animations").array_range()) {
                if (!semantics.animation_ids.contains(animation.at("id").as<std::string>()))
                    continue;
                Json motions = Json::array();
                for (const auto& motion : animation.at("motions").array_range()) {
                    Json frames = Json::array();
                    for (const auto& frame : motion.at("frames").array_range())
                        frames.push_back(Json::object({{"assetId", frame.at("image").at("id")},
                                                       {"durationMs", frame.at("durationMs")}}));
                    motions.push_back(Json::object({{"id", motion.at("id")},
                                                    {"kind", "sprite-sequence"},
                                                    {"markers", motion.at("markers")},
                                                    {"frames", frames}}));
                }
                semantics.world["animations"].push_back(
                    Json::object({{"id", animation.at("id")},
                                  {"canvas", animation.at("canvas")},
                                  {"defaultMotionId", animation.at("defaultMotionId")},
                                  {"motions", motions}}));
            }
            auto room_environment = data.at("environment");
            room_environment["profile"].erase("scalePolicy");
            auto room_layouts = data.at("layouts");
            if (room_lua_project)
                for (auto& layout : room_layouts.array_range())
                    layout["lua"]["text"] = room_lua_project->at("layouts")
                                                .at(layout.at("layoutId").as<std::string>())
                                                .at("data")
                                                .at("lua")
                                                .at("sourceText");
            auto mounted_layouts = lower_focused_room_layout_mounts(
                semantics.layout_mounts, room_layouts, execution.executable_rml_layouts);
            Json room_document = Json::object({{"schema", "noveltea.room-preview"},
                                               {"environment", room_environment},
                                               {"room", semantics.room},
                                               {"world", semantics.world},
                                               {"ui", semantics.ui},
                                               {"luaAdmission", execution.admission},
                                               {"queryState", execution.query_state},
                                               {"composition", execution.composition},
                                               {"layouts", mounted_layouts},
                                               {"cursors", cursors},
                                               {"shaderMaterials", materials}});
            if (!room_model_catalog.is_null())
                room_document["modelCharacterCatalog"] = std::move(room_model_catalog);
            if (spatial.contains("roomStageMounts") &&
                spatial.at("roomStageMounts").contains(options.id)) {
                Json stack = Json::object();
                for (const auto* field :
                     {"stages", "mounts", "compositions", "motionTracks", "animations", "layouts"})
                    stack[field] = data.at(field);
                for (const auto* field : {"preparedVideos", "localization", "typography",
                                          "roomStageMounts", "controllerResources"})
                    if (data.contains(field))
                        stack[field] = data.at(field);
                room_document["spatial"] = std::move(stack);
            }
            data = std::move(room_document);
        } else if (room)
            data = Json::object({{"schema", "noveltea.room-preview"},
                                 {"room", Json::object({{"id", focused_room_id}})},
                                 {"staticProject", std::move(initial_room_project)},
                                 {"spatial", std::move(data)}});
        const auto resource_revision = digest(json_access::dump(staging.manifest));
        const auto document_revision =
            digest(json_access::dump(Json::object({{"sourceRevision", source_revision},
                                                   {"resourceRevision", resource_revision},
                                                   {"data", data}})));
        Json wire =
            Json::object({{"protocol", "noveltea.focused-editor-document"},
                          {"protocolVersion", core::editor::editor_runtime_protocol_version},
                          {"requestId", options.request_id},
                          {"applySequence", 1},
                          {"projectInstanceId", source_revision},
                          {"resourceStageGeneration", 1},
                          {"kind", dialogue_speech                   ? "dialogue-speech-preview"
                                   : character && interactive        ? "character-preview"
                                   : room                            ? "room-preview"
                                   : standalone_layout               ? "layout-preview"
                                   : composition                     ? "composition-preview"
                                   : text_style                      ? "text-style-preview"
                                   : material_preview                ? "material-preview"
                                   : standalone_model && interactive ? "model-preview"
                                                                     : "stage-preview"},
                          {"recordId", room ? focused_room_id : options.id},
                          {"revision", document_revision},
                          {"resourceRevision", resource_revision},
                          {"resources", staging.manifest},
                          {"data", std::move(data)}});
        auto admitted =
            core::editor::decode_focused_editor_document_request_text(json_access::dump(wire));
        if (!admitted)
            throw Failure(4, diagnostic_message(admitted.error()));
        check_cancelled(cancelled);
        const auto current = verify_focused_source_revisions(snapshot, root, cancelled);
        check_cancelled(cancelled);
        if (!current)
            throw Failure(5, "Focused source revision changed during physical preparation.");
        check_cancelled(cancelled);
        fs::remove_all(staging.sources);
        owns_sources = false;
        result.prepared = PreparedFocusedStage{std::move(admitted).value(),
                                               std::move(wire),
                                               staging.resources,
                                               source_revision,
                                               locale,
                                               width,
                                               height,
                                               std::move(model_sample),
                                               std::move(stage_sample),
                                               std::move(capture_speech_target_character),
                                               std::move(capture_motion_track_sample)};
        result.exit_code = 0;
        return result;
    } catch (const NativeCompileDiagnostic& failure) {
        result.exit_code = 4;
        result.diagnostics.push_back(
            {.code = failure.code, .message = failure.what(), .json_pointer = failure.path});
    } catch (const Failure& failure) {
        result.exit_code = failure.code;
        result.diagnostics.push_back({failure.diagnostic_code, failure.what()});
    } catch (const std::exception& error) {
        result.diagnostics.push_back({"focused.preparation.failed", error.what()});
    }
    std::error_code ignored;
    if (owns_sources)
        fs::remove_all(staging.sources, ignored);
    if (owns_resources)
        fs::remove_all(staging.resources, ignored);
    return result;
}

jsoncons::json prepare_editor_focused_working(std::string_view request_text,
                                              const std::function<bool()>& cancelled)
{
    try {
        const auto parsed = json_access::parse(request_text);
        if (!parsed)
            throw Failure(4, "Expected focused unsigned integer: expectedWorkingRevision");
        const auto& request = *parsed;
        const auto object = [](const Json& owner, const char* key) -> const Json& {
            if (!owner.is_object() || !owner.contains(key) || !owner.at(key).is_object())
                throw Failure(4, std::string("Expected focused object: ") + key);
            return owner.at(key);
        };
        const auto string = [](const Json& owner, const char* key) {
            if (!owner.is_object() || !owner.contains(key) || !owner.at(key).is_string())
                throw Failure(4, std::string("Expected focused string: ") + key);
            return owner.at(key).as<std::string>();
        };
        const auto integer = [](const Json& owner, const char* key) {
            if (!owner.is_object() || !owner.contains(key) || !owner.at(key).is_uint64() ||
                owner.at(key).as<std::uint64_t>() > 9'007'199'254'740'991ULL)
                throw Failure(4, std::string("Expected focused unsigned integer: ") + key);
            return owner.at(key).as<std::uint64_t>();
        };
        const auto strings = [&](const Json& owner, const char* key) {
            std::map<std::string, std::string> result;
            for (const auto& [path, value] : object(owner, key).object_range()) {
                if (!value.is_string())
                    throw Failure(4, std::string("Invalid focused source map: ") + key);
                result.emplace(path, value.as<std::string>());
            }
            return result;
        };
        const auto expected = integer(request, "expectedWorkingRevision");
        const auto& detached = object(request, "snapshot");
        const auto admission_revision = string(detached, "sourceRevision");
        if (!detached.contains("accepted") || detached.at("accepted") != true ||
            integer(detached, "workingRevision") != expected ||
            !admission_revision.starts_with("xxh3-128:") || admission_revision.size() != 41)
            throw Failure(5, "Detached focused working revision was not admitted.");
        authoring::ProjectSession::FocusedWorkingPreparation snapshot;
        snapshot.accepted = true;
        snapshot.working_revision = expected;
        snapshot.graph_generation = integer(detached, "graphGeneration");
        if (*snapshot.graph_generation == 0)
            throw Failure(4, "Focused graph generation is missing.");
        snapshot.project_json = json_access::dump(object(detached, "project"));
        snapshot.source_revisions = strings(detached, "sourceRevisions");
        snapshot.text_overlays = strings(detached, "textOverlays");
        snapshot.shader_overlays = strings(detached, "shaderOverlays");
        snapshot.localized_assets = strings(detached, "localizedAssets");
        snapshot.locale = string(detached, "locale");
        if (!detached.contains("owners") || !detached.at("owners").is_array())
            throw Failure(4, "Focused graph owners are missing.");
        for (const auto& owner : detached.at("owners").array_range()) {
            if (!owner.is_string())
                throw Failure(4, "Invalid focused graph owner.");
            snapshot.owners.insert(owner.as<std::string>());
        }
        if (detached.contains("inlineStageOrigin")) {
            const auto& origin = object(detached, "inlineStageOrigin");
            if (origin.size() != 2)
                throw Failure(4, "Invalid focused inline Stage origin.");
            snapshot.inline_stage_origin =
                authoring::ProjectSession::FocusedWorkingPreparation::InlineStageOrigin{
                    string(origin, "room"), string(origin, "local")};
        }
        const auto& preview = object(request, "request");
        FocusedStageOptions options;
        options.context = FocusedPreparationContext::InteractiveEditor;
        if (request.contains("videoPlaceholders"))
            options.video_placeholders = strings(request, "videoPlaceholders");
        options.id = string(preview, "recordId");
        options.subject = string(preview, "subject");
        options.locale = string(preview, "locale");
        options.request_id = string(request, "requestId");
        options.shader_variant = string(request, "shaderVariant");
        if (options.shader_variant != "glsl-330" && options.shader_variant != "essl-300" &&
            options.shader_variant != "metal")
            throw Failure(4, "Unsupported focused Shader variant.");
        const auto family = options.subject == "stage"             ? "stages/"
                            : options.subject == "composition"     ? "compositions/"
                            : options.subject == "layout"          ? "layouts/"
                            : options.subject == "room"            ? "rooms/"
                            : options.subject == "model"           ? "assets/"
                            : options.subject == "material"        ? "materials/"
                            : options.subject == "character"       ? "characters/"
                            : options.subject == "dialogue-speech" ? "dialogues/"
                                                                   : "";
        const auto owns_subject =
            snapshot.inline_stage_origin
                ? options.subject == "stage" &&
                      snapshot.owners.contains("rooms/" + snapshot.inline_stage_origin->room)
            : options.subject == "text-style" ? snapshot.owners.contains("typography")
                                              : !std::string_view(family).empty() &&
                                                    snapshot.owners.contains(family + options.id);
        if (!owns_subject)
            throw Failure(4, "Focused request does not match its admitted graph root.");
        const auto& inputs = object(preview, "previewInputs");
        if (options.subject == "dialogue-speech") {
            options.dialogue_line = string(inputs, "lineId");
            options.editor_sample_time_ms = 0;
        }
        if (options.subject == "character") {
            if (string(inputs, "characterId") != options.id)
                throw Failure(4, "Character preview must match its owning record.");
            options.character_profile = string(inputs, "profileId");
            options.character_pose = string(inputs, "poseId");
            options.character_expression = string(inputs, "expressionId");
            if (inputs.contains("weight")) {
                const auto& weight = inputs.at("weight");
                if (!weight.is_number() ||
                    !core::compiled::valid_expression_weight(weight.as<double>()))
                    throw Failure(4, "Character preview Expression weight must be 0 to 1.");
                options.character_expression_weight = weight.as<double>();
            }
            if (inputs.contains("appearanceId"))
                options.character_appearance = string(inputs, "appearanceId");
            if (inputs.contains("idleId"))
                options.character_idle = string(inputs, "idleId");
            if (inputs.contains("gestureId"))
                options.character_gesture = string(inputs, "gestureId");
            if (inputs.contains("speechPreviewLevel")) {
                const auto& level = inputs.at("speechPreviewLevel");
                if (!level.is_number() || !std::isfinite(level.as<double>()) ||
                    level.as<double>() < 0 || level.as<double>() > 1)
                    throw Failure(4, "Invalid Character speech preview level.");
                options.character_speech_preview = level.as<double>();
            }
            if (inputs.contains("framing")) {
                options.character_framing = string(inputs, "framing");
                if (*options.character_framing != "full" && *options.character_framing != "head")
                    throw Failure(4, "Invalid Character preview framing.");
            }
        }
        if (options.subject == "material")
            options.material_shape = string(inputs, "shape");
        if (inputs.contains("springBonePreview")) {
            if (options.subject != "model" && options.subject != "character" &&
                options.subject != "stage" && options.subject != "composition")
                throw Failure(4, "SpringBone audition requires a spatial preview.");
            options.spring_bone_preview = string(inputs, "springBonePreview");
            if (*options.spring_bone_preview != "neutral" && *options.spring_bone_preview != "live")
                throw Failure(4, "Invalid SpringBone preview policy.");
        }
        if (inputs.contains("externalVrma") || inputs.contains("expressionWeights")) {
            if (options.subject != "model" && options.subject != "character")
                throw Failure(4, "Humanoid audition requires a Model or Character preview.");
            if (inputs.contains("externalVrma")) {
                const auto& vrma = object(inputs, "externalVrma");
                const auto id = string(vrma, "assetId");
                const auto clip = string(vrma, "clip");
                if (vrma.size() != 2 || id.empty() || id.find(':') != std::string::npos ||
                    clip.empty() || clip.size() > 1024)
                    throw Failure(4, "Invalid external VRMA audition selector.");
                options.vrma = id + ":" + clip;
            }
            if (inputs.contains("expressionWeights")) {
                options.expression_weights = object(inputs, "expressionWeights");
                if (options.expression_weights.size() > 8192)
                    throw Failure(4, "Too many VRM expression audition weights.");
                for (const auto& [name, weight] : options.expression_weights.object_range())
                    if (name.empty() || name.size() > 1024 || !weight.is_number() ||
                        !std::isfinite(weight.as<double>()) || weight.as<double>() < 0 ||
                        weight.as<double>() > 1)
                        throw Failure(4, "Invalid VRM expression audition weight.");
            }
        }
        if (options.subject == "model") {
            const auto index = integer(inputs, "sceneIndex");
            if (index > UINT32_MAX)
                throw Failure(4, "Invalid Model preview scene.");
            options.model_scene = static_cast<std::uint32_t>(index);
            options.model_source_revision = string(inputs, "sourceRevision");
            if (inputs.contains("clipIndex") && !inputs.at("clipIndex").is_null()) {
                const auto clip = integer(inputs, "clipIndex");
                if (clip >= core::model_limits::clips)
                    throw Failure(4, "Invalid Model preview clip.");
                options.model_clip = static_cast<std::uint32_t>(clip);
            }
            if (options.vrma && (options.model_clip || inputs.contains("layers")))
                throw Failure(4, "External VRMA audition conflicts with local Model clips.");
            for (const auto* key : {"morphWeights", "nodeVisibility", "layers"})
                if (inputs.contains(key)) {
                    // jsoncons terminates on a keyed write to null.
                    if (options.model_preview_inputs.is_null())
                        options.model_preview_inputs = jsoncons::json::object();
                    options.model_preview_inputs[key] = inputs.at(key);
                }
        }
        if (inputs.contains("hotspotFocus")) {
            if (options.subject != "stage")
                throw Failure(4, "Hotspot Focus is only supported for Stage previews.");
            options.hotspot_focus = object(inputs, "hotspotFocus");
        }
        if (inputs.contains("roomContext")) {
            const auto& context = object(inputs, "roomContext");
            if (options.subject != "stage" || context.size() != 2)
                throw Failure(4, "Room context is only supported for Stage previews.");
            options.room_context =
                FocusedStageOptions::RoomContext{string(context, "room"), string(context, "slot")};
        }
        if (inputs.contains("modelAudition")) {
            if (options.subject != "stage" && options.subject != "composition")
                throw Failure(4, "Model occurrence audition requires a Stage or Composition.");
            options.model_audition = object(inputs, "modelAudition");
            if (options.model_audition.size() != 4 ||
                !options.model_audition.contains("nodePath") ||
                (options.model_audition.contains("clip") ==
                 options.model_audition.contains("layers")) ||
                !options.model_audition.contains("assetId") ||
                !options.model_audition.contains("sourceRevision"))
                throw Failure(4, "Invalid Model audition request.");
        }
        if (options.subject != "layout" && options.subject != "room" &&
            options.subject != "dialogue-speech") {
            if (!inputs.contains("sampleTimeMs"))
                throw Failure(4, "Focused sample time is missing.");
            if (!inputs.at("sampleTimeMs").is_null())
                options.editor_sample_time_ms = integer(inputs, "sampleTimeMs");
        }
        if (options.subject == "composition") {
            options.space = string(inputs, "space");
            if (options.space != "canvas-2d" && options.space != "world-3d")
                throw Failure(4, "Invalid focused Composition space.");
            options.inputs = object(inputs, "testInputs");
        }
        if (options.subject == "text-style" && inputs.contains("sampleText"))
            options.sample_text = string(inputs, "sampleText");
        if (options.subject == "text-style" && inputs.contains("playback")) {
            if (!inputs.at("playback").is_bool())
                throw Failure(4, "Invalid focused Text Style playback preference.");
            options.text_playback = inputs.at("playback").as<bool>();
        }
        const auto& display = object(preview, "displayPreference");
        const auto mode = string(display, "mode");
        if (mode == "custom") {
            const auto& ratio = object(display, "aspectRatio");
            const auto orientation = string(display, "orientation");
            if (orientation != "portrait" && orientation != "landscape")
                throw Failure(4, "Invalid focused display orientation.");
            options.editor_display = FocusedEditorDisplayPreference{
                integer(ratio, "width"), integer(ratio, "height"), orientation == "portrait"};
        } else if (mode != "project")
            throw Failure(4, "Invalid focused display mode.");
        const auto root_text = string(request, "projectRoot");
        const auto staging_text = string(request, "privateRoot");
        const auto root = fs::path(std::u8string(root_text.begin(), root_text.end()));
        const auto staging = fs::path(std::u8string(staging_text.begin(), staging_text.end()));
        std::optional<fs::path> cancel_marker;
        if (request.contains("cancelMarkerPath") && !request.at("cancelMarkerPath").is_null()) {
            const auto marker_text = string(request, "cancelMarkerPath");
            const auto marker = fs::path(std::u8string(marker_text.begin(), marker_text.end()));
            if (!marker.is_absolute())
                throw Failure(4, "Focused cancel marker path must be absolute.");
            cancel_marker = marker;
        }
        const auto effective_cancelled = [cancelled, cancel_marker]() {
            if (cancelled && cancelled())
                return true;
            if (cancel_marker) {
                std::error_code error;
                if (fs::exists(*cancel_marker, error))
                    return true;
            }
            return false;
        };
        const auto prepared =
            prepare_focused_stage(snapshot, root, staging, options, effective_cancelled);
        Json diagnostics = Json::array();
        for (const auto& diagnostic : prepared.diagnostics) {
            const auto severity = diagnostic.severity == core::ErrorSeverity::Info      ? "info"
                                  : diagnostic.severity == core::ErrorSeverity::Warning ? "warning"
                                                                                        : "error";
            diagnostics.push_back(Json::object(
                {{"code", diagnostic.code},
                 {"message", diagnostic.message},
                 {"path", diagnostic.json_pointer.empty() ? "/" : diagnostic.json_pointer},
                 {"severity", severity}}));
        }
        if (!prepared.prepared)
            return Json::object({{"ok", false}, {"diagnostics", std::move(diagnostics)}});
        return Json::object({{"ok", true},
                             {"workingRevision", expected},
                             {"admissionSourceRevision", admission_revision},
                             {"sourceRevision", prepared.prepared->source_revision},
                             {"document", prepared.prepared->request_wire},
                             {"diagnostics", std::move(diagnostics)}});
    } catch (const std::exception& error) {
        return Json::object(
            {{"ok", false},
             {"diagnostics", Json::array({Json::object({{"code", "focused.preparation.failed"},
                                                        {"message", error.what()},
                                                        {"path", "/"},
                                                        {"severity", "error"}})})}});
    }
}
} // namespace noveltea::cli
