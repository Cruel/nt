#include "noveltea/core/prepared_model_codec.hpp"
#include "noveltea/core/utf8_validation.hpp"

#define MINIZ_NO_ZLIB_APIS
#if __has_include(<miniz/miniz.h>)
#include <miniz/miniz.h>
#else
#include <miniz.h>
#endif

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <string_view>

namespace noveltea::core {
namespace {
constexpr std::uint32_t magic = 0x4d50544e;           // NTPM in little endian
constexpr std::uint32_t humanoid_layout = 0x3352564e; // NVR3 in little endian
constexpr auto absent = std::numeric_limits<std::uint32_t>::max();
constexpr std::size_t max_artifact_bytes = prepared_model_max_artifact_bytes;

Diagnostic malformed(std::string message) { return {"model.prepared_invalid", std::move(message)}; }

std::optional<ModelImageInfo> png_header(std::span<const std::byte> bytes)
{
    const auto byte = [&](std::size_t i) { return std::to_integer<std::uint32_t>(bytes[i]); };
    const auto word = [&](std::size_t i) {
        return (byte(i) << 24) | (byte(i + 1) << 16) | (byte(i + 2) << 8) | byte(i + 3);
    };
    constexpr std::array<unsigned, 8> signature{137, 80, 78, 71, 13, 10, 26, 10};
    if (bytes.size() < 33 || word(8) != 13 || word(12) != 0x49484452)
        return {};
    for (std::size_t i = 0; i < signature.size(); ++i)
        if (byte(i) != signature[i])
            return {};
    ModelImageInfo info{word(16), word(20), byte(25) == 4 || byte(25) == 6};
    const auto depth = byte(24);
    const auto color = byte(25);
    const bool valid_depth =
        color == 0   ? (depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16)
        : color == 3 ? (depth == 1 || depth == 2 || depth == 4 || depth == 8)
                     : (color == 2 || color == 4 || color == 6) && (depth == 8 || depth == 16);
    if (!valid_depth || byte(26) != 0 || byte(27) != 0 || byte(28) > 1)
        return {};
    bool idat = false;
    bool palette = false;
    bool after_idat = false;
    bool transparency = false;
    for (std::size_t i = 8; bytes.size() - i >= 12;) {
        const auto length = word(i);
        const auto type = word(i + 4);
        if (length > bytes.size() - i - 12)
            return {};
        const auto crc = mz_crc32(
            MZ_CRC32_INIT, reinterpret_cast<const mz_uint8*>(bytes.data() + i + 4), length + 4);
        if (crc != word(i + 8 + length))
            return {};
        if (type == 0x49484452 && i != 8) // IHDR
            return {};
        if (type == 0x504c5445) { // PLTE
            if (palette || idat || length == 0 || length > 768 || length % 3 || color == 0 ||
                color == 4)
                return {};
            palette = true;
        }
        if (type == 0x74524e53) { // tRNS
            if (idat || transparency || color == 4 || color == 6 ||
                (color == 3 && (!palette || length == 0 || length > 256)) ||
                (color == 0 && length != 2) || (color == 2 && length != 6))
                return {};
            transparency = true;
            info.has_alpha = true;
        }
        if (type == 0x49444154) { // IDAT
            if (after_idat || (color == 3 && !palette))
                return {};
            idat = true;
        } else if (idat) {
            after_idat = true;
        }
        if (type == 0x49454e44) // IEND
            return idat && length == 0 && i + 12 == bytes.size() ? std::optional(info)
                                                                 : std::nullopt;
        i += 12 + length;
    }
    return {};
}

std::optional<ModelImageInfo> jpeg_header(std::span<const std::byte> bytes)
{
    const auto byte = [&](std::size_t i) { return std::to_integer<std::uint32_t>(bytes[i]); };
    const auto word = [&](std::size_t i) { return (byte(i) << 8) | byte(i + 1); };
    if (bytes.size() < 4 || word(0) != 0xffd8)
        return {};
    std::optional<ModelImageInfo> info;
    bool scan = false, in_scan = false;
    for (std::size_t i = 2; i < bytes.size();) {
        if (byte(i++) != 0xff) {
            if (in_scan)
                continue;
            return {};
        }
        while (i < bytes.size() && byte(i) == 0xff)
            ++i;
        if (i == bytes.size())
            return {};
        const auto marker = byte(i++);
        if (in_scan && (marker == 0 || (marker >= 0xd0 && marker <= 0xd7)))
            continue;
        in_scan = false;
        if (marker == 0xd9)
            return scan && i == bytes.size() ? info : std::nullopt;
        if (marker == 0 || marker == 0xd8 || (marker >= 0xd0 && marker <= 0xd7) ||
            bytes.size() - i < 2)
            return {};
        const auto length = word(i);
        if (length < 2 || length > bytes.size() - i)
            return {};
        if (marker == 0xc0 || marker == 0xc1 || marker == 0xc2) {
            if (info || length < 8 || byte(i + 2) != 8 || length != 8 + 3 * byte(i + 7))
                return {};
            info = ModelImageInfo{word(i + 5), word(i + 3), false};
        }
        if (marker == 0xda) {
            if (!info || length < 6 || length != 6 + 2 * byte(i + 2))
                return {};
            scan = in_scan = true;
        }
        i += length;
    }
    return {};
}

template<class Range> bool finite(const Range& range)
{
    return std::all_of(range.begin(), range.end(),
                       [](float value) { return std::isfinite(value); });
}

bool valid_index(std::optional<std::uint32_t> index, std::size_t count)
{
    return !index || *index < count;
}

bool valid_bounds(const PreparedModelBounds& bounds)
{
    if (!finite(bounds.min) || !finite(bounds.max))
        return false;
    for (std::size_t axis = 0; axis < 3; ++axis)
        if (bounds.min[axis] > bounds.max[axis])
            return false;
    return true;
}

bool contains_point(const PreparedModelBounds& bounds, Vec3 point)
{
    const std::array coordinates{point.x, point.y, point.z};
    if (!finite(coordinates))
        return false;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        // Host and player can use different floating-point contraction settings.
        const auto tolerance = 4 * std::numeric_limits<float>::epsilon() *
                               std::max({1.0f, std::abs(coordinates[axis]),
                                         std::abs(bounds.min[axis]), std::abs(bounds.max[axis])});
        if (coordinates[axis] < bounds.min[axis] - tolerance ||
            coordinates[axis] > bounds.max[axis] + tolerance)
            return false;
    }
    return true;
}

bool valid_deformation(const PreparedModel& model)
{
    if (model.skins.size() > model_limits::skins)
        return false;
    for (const auto& skin : model.skins) {
        if (!valid_utf8(skin.name) || skin.joints.empty() ||
            skin.joints.size() > model_limits::skin_joints)
            return false;
        std::vector<bool> seen(model.nodes.size());
        for (const auto& joint : skin.joints) {
            if (joint.node >= model.nodes.size() || seen[joint.node] ||
                !inverse_affine(joint.inverse_bind))
                return false;
            seen[joint.node] = true;
        }
    }
    // Multiple nodes can share one mesh/skin pair. Check the geometry only once
    // per pairing, and require the same validated envelopes on every instance.
    std::map<std::pair<std::uint32_t, std::uint32_t>,
             const std::vector<PreparedModelJointEnvelope>*>
        validated;
    for (const auto& node : model.nodes) {
        if (!valid_index(node.skin, model.skins.size()) ||
            !valid_index(node.mesh, model.meshes.size()))
            return false;
        if (!node.mesh) {
            if (node.skin || !node.morph_weights.empty() || !node.joint_envelopes.empty())
                return false;
            continue;
        }
        const auto& mesh = model.meshes[*node.mesh];
        if ((!node.morph_weights.empty() &&
             node.morph_weights.size() != mesh.morph_targets.size()) ||
            !finite(node.morph_weights))
            return false;
        if (!node.skin) {
            if (!node.joint_envelopes.empty())
                return false;
            continue;
        }
        const auto [cached, inserted] =
            validated.try_emplace(std::pair{*node.mesh, *node.skin}, &node.joint_envelopes);
        if (!inserted) {
            if (*cached->second != node.joint_envelopes)
                return false;
            continue;
        }
        const auto& skin = model.skins[*node.skin];
        const auto joint_count = skin.joints.size();
        std::vector<bool> influencing(joint_count);
        std::vector<const PreparedModelJointEnvelope*> envelopes(joint_count);
        for (const auto& envelope : node.joint_envelopes) {
            if (envelope.joint >= joint_count || envelopes[envelope.joint] ||
                !valid_bounds(envelope.rest))
                return false;
            envelopes[envelope.joint] = &envelope;
            for (const auto& [target, bounds] : envelope.morph_deltas)
                if (target >= mesh.morph_targets.size() || !valid_bounds(bounds) ||
                    !contains_point(bounds, {}))
                    return false;
        }
        for (const auto& primitive : mesh.primitives) {
            if (!primitive.has_skin_weights)
                return false;
            for (const auto& vertex : primitive.vertices)
                for (std::size_t i = 0; i < vertex.joints.size(); ++i) {
                    if (vertex.joints[i] >= joint_count)
                        return false;
                    if (vertex.weights[i] > 0) {
                        const auto joint = vertex.joints[i];
                        influencing[joint] = true;
                        if (!envelopes[joint] ||
                            !contains_point(envelopes[joint]->rest,
                                            transform_point(skin.joints[joint].inverse_bind,
                                                            {vertex.position[0], vertex.position[1],
                                                             vertex.position[2]})))
                            return false;
                    }
                }
            for (std::uint32_t target = 0; target < primitive.morph_deltas.size(); ++target)
                for (const auto& delta : primitive.morph_deltas[target]) {
                    if (delta.position == std::array<float, 3>{})
                        continue;
                    const auto& vertex = primitive.vertices[delta.vertex];
                    for (std::size_t i = 0; i < vertex.joints.size(); ++i) {
                        if (vertex.weights[i] == 0)
                            continue;
                        const auto joint = vertex.joints[i];
                        const auto& envelope = *envelopes[joint];
                        const auto bounds = envelope.morph_deltas.find(target);
                        const auto local = transform_vector(
                            skin.joints[joint].inverse_bind,
                            {delta.position[0], delta.position[1], delta.position[2]});
                        if (local != Vec3{} && (bounds == envelope.morph_deltas.end() ||
                                                !contains_point(bounds->second, local)))
                            return false;
                    }
                }
        }
        for (std::size_t joint = 0; joint < joint_count; ++joint)
            if (influencing[joint] != (envelopes[joint] != nullptr))
                return false;
    }
    return true;
}

template<class E> bool valid_enum(E value, E last)
{
    return static_cast<unsigned>(value) <= static_cast<unsigned>(last);
}

bool valid_texture(const PreparedModelTextureSlot& slot, std::size_t image_count,
                   std::size_t& slots)
{
    return ++slots <= model_limits::texture_slots && slot.image < image_count &&
           valid_enum(slot.wrap_u, ModelWrap::MirroredRepeat) &&
           valid_enum(slot.wrap_v, ModelWrap::MirroredRepeat) &&
           valid_enum(slot.min_filter, ModelFilter::Linear) &&
           valid_enum(slot.mag_filter, ModelFilter::Linear) &&
           valid_enum(slot.mip_filter, ModelMipFilter::Linear) && finite(slot.offset) &&
           finite(slot.scale) && std::isfinite(slot.rotation);
}

bool finite_vec(Vec3 value) { return finite(std::array{value.x, value.y, value.z}); }
bool finite_vec(Vec2 value) { return finite(std::array{value.x, value.y}); }
bool unit(float value) { return value >= 0 && value <= 1; }
bool unit_color(Vec3 value) { return unit(value.x) && unit(value.y) && unit(value.z); }
bool valid_quaternion(Quaternion q)
{
    const auto norm = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    return std::isfinite(norm) && std::abs(norm - 1) <= 1e-3f;
}

bool valid_material(const PreparedModelMaterial& material, std::size_t image_count,
                    std::size_t& slots)
{
    const auto unit = [](float value) { return value >= 0 && value <= 1; };
    if (!finite(material.base_color) || !std::isfinite(material.alpha_cutoff) ||
        !valid_enum(material.alpha_mode, ModelAlphaMode::Blend) || material.alpha_cutoff < 0 ||
        !std::all_of(material.base_color.begin(), material.base_color.end(), unit) ||
        !unit(material.metallic_factor) || !unit(material.roughness_factor) ||
        !unit(material.occlusion_strength) || !std::isfinite(material.normal_scale) ||
        !finite(material.emissive_factor) ||
        std::any_of(material.emissive_factor.begin(), material.emissive_factor.end(),
                    [](float value) { return value < 0; }))
        return false;
    for (const auto channel : model_texture_channels) {
        const auto& texture = material.texture(channel);
        if (!texture)
            continue;
        const auto& slot = *texture;
        if (!valid_texture(slot, image_count, slots))
            return false;
    }
    if (material.mtoon) {
        const auto& toon = *material.mtoon;
        if (material.unlit || toon.render_queue_offset < (toon.transparent_with_z_write ? 0 : -9) ||
            toon.render_queue_offset > (toon.transparent_with_z_write ? 9 : 0) ||
            !valid_enum(toon.outline_mode, ModelMToonOutlineMode::ScreenCoordinates) ||
            !unit_color(toon.shade_color) || !unit_color(toon.matcap_factor) ||
            !unit_color(toon.parametric_rim_color) || !unit_color(toon.outline_color) ||
            !finite(std::array{toon.shading_shift, toon.shading_shift_texture_scale,
                               toon.parametric_rim_fresnel_power, toon.parametric_rim_lift,
                               toon.outline_width, toon.uv_animation_scroll_x,
                               toon.uv_animation_scroll_y, toon.uv_animation_rotation}) ||
            !unit(toon.shading_toony) || !unit(toon.gi_equalization) ||
            !unit(toon.rim_lighting_mix) || !unit(toon.outline_lighting_mix) ||
            toon.parametric_rim_fresnel_power < 0 || toon.outline_width < 0)
            return false;
        for (const auto member : PreparedModelMToon::texture_members)
            if (toon.*member && !valid_texture(*(toon.*member), image_count, slots))
                return false;
    }
    return true;
}

// Check the tree without recursion, including nodes outside the selected scenes.
bool valid_hierarchy(const PreparedModel& model)
{
    if ((!model.animation_only && model.scenes.empty()) ||
        !valid_index(model.default_scene, model.scenes.size()))
        return false;
    std::vector<std::uint32_t> parents(model.nodes.size(), absent);
    for (std::uint32_t i = 0; i < model.nodes.size(); ++i) {
        const auto& node = model.nodes[i];
        if (!valid_utf8(node.name) || !valid_index(node.mesh, model.meshes.size()) ||
            !inverse_affine(node.local))
            return false;
        if (node.rest_trs) {
            const auto& rest = *node.rest_trs;
            const auto matrix = local_matrix(rest);
            if (!matrix || rest.pivot != Vec3{} || rest.billboard != Billboard::None)
                return false;
            for (std::size_t j = 0; j < matrix->size(); ++j)
                if (std::abs(static_cast<double>((*matrix)[j]) - node.local[j]) >
                    1e-5 * std::max(1.0, std::abs(static_cast<double>(node.local[j]))))
                    return false;
        }
        for (const auto child : node.children) {
            if (child >= model.nodes.size() || parents[child] != absent)
                return false;
            parents[child] = i;
        }
    }
    // Each node's depth is computed once, and parent chains cannot exceed the depth budget.
    std::vector<std::uint32_t> depths(model.nodes.size());
    for (std::uint32_t i = 0; i < model.nodes.size(); ++i) {
        std::array<std::uint32_t, model_limits::hierarchy_depth> chain{};
        std::size_t length = 0;
        auto current = i;
        while (current != absent && depths[current] == 0) {
            if (length == chain.size())
                return false;
            chain[length++] = current;
            current = parents[current];
        }
        auto depth = current == absent ? 0u : depths[current];
        if (depth + length > model_limits::hierarchy_depth)
            return false;
        while (length)
            depths[chain[--length]] = ++depth;
    }
    std::vector<std::uint32_t> subtree_sizes(model.nodes.size(), 1);
    // Descendants are accumulated before parents; at most 64 passes over the hierarchy.
    for (auto depth = model_limits::hierarchy_depth; depth > 1; --depth) {
        for (std::uint32_t i = 0; i < model.nodes.size(); ++i) {
            if (depths[i] != depth)
                continue;
            auto& size = subtree_sizes[parents[i]];
            size = std::min(model_limits::scene_nodes + 1, size + subtree_sizes[i]);
        }
    }
    for (const auto& scene : model.scenes) {
        std::uint32_t count = 0;
        if (!valid_utf8(scene.name) || scene.roots.size() > model_limits::scene_nodes)
            return false;
        for (std::size_t i = 0; i < scene.roots.size(); ++i) {
            const auto root = scene.roots[i];
            if (root >= model.nodes.size() || parents[root] != absent ||
                std::find(scene.roots.begin(), scene.roots.begin() + i, root) !=
                    scene.roots.begin() + i)
                return false;
            count += subtree_sizes[root];
            if (count > model_limits::scene_nodes)
                return false;
        }
    }
    return true;
}

bool valid_humanoid(const PreparedModel& model, const PreparedHumanoidRig& rig)
{
    if (!std::isfinite(rig.rest_hips_height) || rig.bones.size() > model_limits::humanoid_bones)
        return false;
    for (const auto required : required_humanoid_bones)
        if (!rig.bones.contains(required))
            return false;
    // valid_hierarchy has already admitted all child indices and tree depth.
    std::vector<std::uint32_t> parents(model.nodes.size(), absent);
    for (std::uint32_t node = 0; node < model.nodes.size(); ++node)
        for (const auto child : model.nodes[node].children)
            parents[child] = node;
    std::vector<bool> checked_rest(model.nodes.size());
    std::vector<bool> used(model.nodes.size());
    for (const auto& [name, bone] : rig.bones) {
        if (std::ranges::find(humanoid_bone_names, name) == humanoid_bone_names.end() ||
            bone.node >= model.nodes.size() || used[bone.node] ||
            !valid_quaternion(bone.rest_local_orientation) ||
            !valid_quaternion(bone.rest_world_orientation))
            return false;
        used[bone.node] = true;
        for (auto cursor = bone.node; cursor != absent && !checked_rest[cursor];
             cursor = parents[cursor]) {
            const auto& node = model.nodes[cursor];
            const auto rest =
                node.rest_trs ? node.rest_trs : decompose_model_rest_matrix(node.local);
            if (!rest || rest->scale.x <= 0 || rest->scale.y <= 0 || rest->scale.z <= 0)
                return false;
            checked_rest[cursor] = true;
        }
    }
    for (const auto& [name, bone] : rig.bones) {
        const auto parent_of = [](std::string_view child) {
            const auto found = std::ranges::find(humanoid_bone_names, child);
            return humanoid_bone_parents[found - humanoid_bone_names.begin()];
        };
        auto expected = parent_of(name);
        if ((name == "upperChest" || name.ends_with("Intermediate") || name.ends_with("Distal") ||
             name.ends_with("ThumbProximal")) &&
            !rig.bones.contains(expected))
            return false;
        while (!expected.empty() && !rig.bones.contains(expected))
            expected = parent_of(expected);
        auto actual = parents[bone.node];
        while (actual != absent && !used[actual])
            actual = parents[actual];
        const auto mapped_parent = rig.bones.find(expected);
        if (actual != (mapped_parent == rig.bones.end() ? absent : mapped_parent->second.node))
            return false;
    }
    return true;
}

bool valid_vrm(const PreparedModel& model, std::size_t trs_clips)
{
    if (model.animation_only != model.vrma.has_value() || (model.vrm && model.vrma) ||
        (model.animation_only && (!model.meshes.empty() || model.nodes.empty())))
        return false;
    if (model.vrm) {
        const auto& vrm = *model.vrm;
        const auto& meta = vrm.meta;
        if (!valid_humanoid(model, vrm.humanoid) || meta.name.empty() || meta.authors.empty() ||
            meta.license_url.empty() || !valid_index(meta.thumbnail_image, model.images.size()))
            return false;
        for (const auto* value :
             {&meta.name, &meta.version, &meta.copyright_information, &meta.contact_information,
              &meta.third_party_licenses, &meta.license_url, &meta.avatar_permission,
              &meta.commercial_usage, &meta.credit_notation, &meta.modification,
              &meta.other_license_url})
            if (!valid_utf8(*value))
                return false;
        for (const auto* strings : {&meta.authors, &meta.references})
            for (const auto& value : *strings)
                if (!valid_utf8(value) || value.empty())
                    return false;
        const auto one_of = [](std::string_view value,
                               std::initializer_list<std::string_view> allowed) {
            return std::ranges::find(allowed, value) != allowed.end();
        };
        if (!one_of(meta.avatar_permission,
                    {"onlyAuthor", "onlySeparatelyLicensedPerson", "everyone"}) ||
            !one_of(meta.commercial_usage,
                    {"personalNonProfit", "personalProfit", "corporation"}) ||
            !one_of(meta.credit_notation, {"required", "unnecessary"}) ||
            !one_of(meta.modification,
                    {"prohibited", "allowModification", "allowModificationRedistribution"}))
            return false;
        for (const auto& [name, expression] : vrm.expressions) {
            if (name.empty() || !valid_utf8(name) ||
                !valid_enum(expression.override_blink, ModelExpressionOverride::Blend) ||
                !valid_enum(expression.override_look_at, ModelExpressionOverride::Blend) ||
                !valid_enum(expression.override_mouth, ModelExpressionOverride::Blend))
                return false;
            for (const auto& bind : expression.morph_binds) {
                if (bind.node >= model.nodes.size() || !unit(bind.weight))
                    return false;
                const auto mesh = model.nodes[bind.node].mesh;
                if (!mesh || *mesh >= model.meshes.size() ||
                    bind.target >= model.meshes[*mesh].morph_targets.size())
                    return false;
            }
            for (const auto& bind : expression.color_binds)
                if (bind.material >= model.materials.size() ||
                    !valid_enum(bind.type, ModelExpressionColor::OutlineColor) ||
                    !finite(bind.target_value))
                    return false;
            for (const auto& bind : expression.texture_binds)
                if (bind.material >= model.materials.size() || !finite_vec(bind.scale) ||
                    !finite_vec(bind.offset))
                    return false;
        }
        if (vrm.look_at) {
            const auto& look = *vrm.look_at;
            if (!finite_vec(look.offset_from_head) ||
                !valid_enum(look.type, ModelLookAtType::Expression))
                return false;
            for (const auto* range : {&look.horizontal_inner, &look.horizontal_outer,
                                      &look.vertical_down, &look.vertical_up})
                if (!std::isfinite(range->input_max_degrees) || range->input_max_degrees < 0 ||
                    range->input_max_degrees > 180 || !std::isfinite(range->output_scale) ||
                    range->output_scale < 0)
                    return false;
        }
    }
    if (model.vrma) {
        const auto& vrma = *model.vrma;
        if (!valid_humanoid(model, vrma.humanoid) || vrma.clips.empty() ||
            vrma.clips.size() > model_limits::clips)
            return false;
        std::vector<bool> seen(trs_clips);
        for (const auto& clip : vrma.clips) {
            if (!valid_utf8(clip.name) || !std::isfinite(clip.duration) || clip.duration <= 0 ||
                (!clip.model_clip && clip.expressions.empty() && !clip.look_at) ||
                !valid_index(clip.model_clip, trs_clips))
                return false;
            if (clip.model_clip) {
                if (seen[*clip.model_clip])
                    return false;
                seen[*clip.model_clip] = true;
                if (!model.clips.empty()) {
                    const auto sections = inspect_model_clip(model.clips[*clip.model_clip],
                                                             model.nodes.size(), &model);
                    if (!sections || sections->animation.empty() ||
                        sections->duration != clip.duration)
                        return false;
                    std::vector<bool> humanoid_nodes(model.nodes.size());
                    for (const auto& [name, bone] : vrma.humanoid.bones) {
                        (void)name;
                        humanoid_nodes[bone.node] = true;
                    }
                    for (std::size_t node = 0; node < sections->masks.size(); ++node)
                        if (sections->masks[node] != std::byte{} && !humanoid_nodes[node])
                            return false;
                }
            }
            std::map<std::string, bool> names;
            for (const auto& track : clip.expressions) {
                if (track.expression.empty() || !valid_utf8(track.expression) ||
                    !names.emplace(track.expression, true).second ||
                    !valid_enum(track.interpolation, ModelMorphInterpolation::CubicSpline) ||
                    track.keys.empty() || track.keys.size() > model_limits::channel_keys)
                    return false;
                float prior = -1;
                for (const auto& key : track.keys) {
                    if (!finite(std::array{key.time, key.value, key.in_tangent, key.out_tangent}) ||
                        key.time < 0 || key.time <= prior || key.time > clip.duration ||
                        !unit(key.value) ||
                        (track.interpolation != ModelMorphInterpolation::CubicSpline &&
                         (key.in_tangent != 0 || key.out_tangent != 0)))
                        return false;
                    prior = key.time;
                }
            }
            if (clip.look_at) {
                const auto& track = *clip.look_at;
                if (!valid_enum(track.interpolation, ModelMorphInterpolation::CubicSpline) ||
                    track.keys.empty() || track.keys.size() > model_limits::channel_keys)
                    return false;
                float prior = -1;
                for (const auto& key : track.keys) {
                    if (!std::isfinite(key.time) || key.time < 0 || key.time <= prior ||
                        key.time > clip.duration || !valid_quaternion(key.value) ||
                        !finite(key.in_tangent) || !finite(key.out_tangent) ||
                        (track.interpolation != ModelMorphInterpolation::CubicSpline &&
                         (key.in_tangent != std::array<float, 4>{} ||
                          key.out_tangent != std::array<float, 4>{})))
                        return false;
                    prior = key.time;
                }
            }
        }
        if (std::ranges::find(seen, false) != seen.end())
            return false;
    }
    if (model.constraints.size() > model_limits::constraints)
        return false;
    std::vector<std::optional<std::uint32_t>> dependencies(model.nodes.size());
    for (const auto& constraint : model.constraints) {
        if (constraint.node >= model.nodes.size() || constraint.source >= model.nodes.size() ||
            dependencies[constraint.node] || !unit(constraint.weight) ||
            !valid_enum(constraint.type, ModelConstraintType::Rotation) ||
            !valid_enum(constraint.axis, ModelConstraintAxis::NegativeZ))
            return false;
        dependencies[constraint.node] = constraint.source;
    }
    for (const auto& constraint : model.constraints) {
        auto cursor = dependencies[constraint.node];
        for (std::size_t depth = 0; cursor; ++depth) {
            if (depth >= model.constraints.size() || *cursor == constraint.node)
                return false;
            cursor = dependencies[*cursor];
        }
    }
    if (model.spring_bones) {
        const auto& bones = *model.spring_bones;
        if (bones.colliders.size() > model_limits::spring_colliders ||
            bones.collider_groups.size() > model_limits::spring_collider_groups ||
            bones.springs.size() > model_limits::springs)
            return false;
        for (const auto& collider : bones.colliders)
            if (collider.node >= model.nodes.size() ||
                !valid_enum(collider.type, ModelSpringColliderType::Plane) ||
                !finite_vec(collider.offset) || !finite_vec(collider.tail) ||
                !finite_vec(collider.normal) || !std::isfinite(collider.radius) ||
                collider.radius < 0 ||
                (collider.type == ModelSpringColliderType::Plane &&
                 (std::abs(std::hypot(collider.normal.x, collider.normal.y, collider.normal.z) -
                           1) > 1e-3f ||
                  collider.inside)))
                return false;
        for (const auto& group : bones.collider_groups) {
            if (!valid_utf8(group.name) || group.colliders.empty())
                return false;
            std::vector<bool> seen(bones.colliders.size());
            for (const auto collider : group.colliders) {
                if (collider >= bones.colliders.size() || seen[collider])
                    return false;
                seen[collider] = true;
            }
        }
        std::size_t joints = 0, interactions = 0;
        for (const auto& spring : bones.springs) {
            if (!valid_utf8(spring.name) || !valid_index(spring.center, model.nodes.size()) ||
                spring.joints.empty() ||
                spring.joints.size() > model_limits::spring_joints - joints)
                return false;
            joints += spring.joints.size();
            std::vector<bool> seen(model.nodes.size());
            for (const auto& joint : spring.joints) {
                if (joint.node >= model.nodes.size() || seen[joint.node] ||
                    !std::isfinite(joint.hit_radius) || joint.hit_radius < 0 ||
                    !std::isfinite(joint.stiffness) || joint.stiffness < 0 ||
                    !std::isfinite(joint.gravity_power) || joint.gravity_power < 0 ||
                    !finite_vec(joint.gravity_direction) || !unit(joint.drag_force))
                    return false;
                seen[joint.node] = true;
            }
            std::vector<bool> groups(bones.collider_groups.size());
            for (const auto group : spring.collider_groups) {
                if (group >= bones.collider_groups.size() || groups[group])
                    return false;
                groups[group] = true;
                interactions +=
                    spring.joints.size() * bones.collider_groups[group].colliders.size();
                if (interactions > model_limits::spring_interactions)
                    return false;
            }
        }
    }
    return true;
}

bool valid_model(const PreparedModel& model, std::optional<std::size_t> pending_trs_clips = {})
{
    if (model.nodes.size() > model_limits::asset_nodes ||
        model.scenes.size() > model_limits::asset_scenes || model.meshes.size() >= absent ||
        model.materials.size() >= absent || model.images.size() >= absent)
        return false;
    if (model.clips.size() > model_limits::clips)
        return false;
    for (const auto& clip : model.clips)
        if (!inspect_model_clip(clip, model.nodes.size(), &model))
            return false;
    std::size_t vertices = 0, indices = 0, slots = 0, deltas = 0;
    std::size_t raster_bytes = model_decoded_image_bytes;
    for (const auto& mesh : model.meshes) {
        if (mesh.primitives.empty() || mesh.morph_targets.size() > model_limits::morph_targets)
            return false;
        for (const auto& target : mesh.morph_targets)
            if (!valid_utf8(target.name) || !std::isfinite(target.default_weight) ||
                (target.position_deltas && (!valid_bounds(*target.position_deltas) ||
                                            !contains_point(*target.position_deltas, {}))))
                return false;
        for (const auto& primitive : mesh.primitives) {
            if (primitive.vertices.empty() ||
                primitive.vertices.size() > model_limits::primitive_vertices ||
                primitive.indices.empty() || primitive.indices.size() % 3 ||
                primitive.vertices.size() > model_limits::vertices - vertices ||
                primitive.indices.size() > model_limits::indices - indices ||
                !valid_index(primitive.material, model.materials.size()) ||
                primitive.morph_deltas.size() != mesh.morph_targets.size() ||
                (!primitive.mouth_mask.empty() &&
                 (mesh.morph_targets.empty() ||
                  primitive.mouth_mask.size() != primitive.vertices.size() ||
                  std::ranges::none_of(primitive.mouth_mask,
                                       [](auto coverage) { return coverage != 0; }))))
                return false;
            vertices += primitive.vertices.size();
            indices += primitive.indices.size();
            for (const auto& vertex : primitive.vertices) {
                if (!finite(vertex.position) || !finite(vertex.normal) || !finite(vertex.tangent) ||
                    (vertex.tangent[3] != 1 && vertex.tangent[3] != -1) || !finite(vertex.uv) ||
                    !finite(vertex.color))
                    return false;
                float sum = 0;
                for (const auto weight : vertex.weights) {
                    if (!std::isfinite(weight) || weight < 0 || weight > 1)
                        return false;
                    sum += weight;
                }
                if (std::abs(sum - 1) > 1e-5f ||
                    (!primitive.has_skin_weights &&
                     (vertex.joints != std::array<std::uint8_t, 4>{} ||
                      vertex.weights != std::array<float, 4>{1, 0, 0, 0})))
                    return false;
            }
            for (std::size_t target_index = 0; target_index < primitive.morph_deltas.size();
                 ++target_index) {
                const auto& target = primitive.morph_deltas[target_index];
                if (target.size() > model_limits::sparse_morph_deltas - deltas)
                    return false;
                deltas += target.size();
                std::optional<std::uint32_t> prior;
                for (const auto& delta : target) {
                    if (delta.vertex >= primitive.vertices.size() ||
                        (prior && *prior >= delta.vertex) || !finite(delta.position) ||
                        (delta.normal && !finite(*delta.normal)) ||
                        (delta.tangent && !finite(*delta.tangent)))
                        return false;
                    const auto significant = [](const auto& values) {
                        return std::ranges::any_of(values, [](float value) {
                            return std::abs(value) > model_limits::morph_delta_epsilon;
                        });
                    };
                    if ((delta.normal && !significant(*delta.normal)) ||
                        (delta.tangent && !significant(*delta.tangent)) ||
                        (!significant(delta.position) && !delta.normal && !delta.tangent))
                        return false;
                    const auto& bounds = mesh.morph_targets[target_index].position_deltas;
                    if (delta.position != std::array<float, 3>{} &&
                        (!bounds || !contains_point(*bounds, {delta.position[0], delta.position[1],
                                                              delta.position[2]})))
                        return false;
                    prior = delta.vertex;
                }
            }
            for (const auto index : primitive.indices)
                if (index >= primitive.vertices.size())
                    return false;
        }
    }
    for (const auto& material : model.materials) {
        if (!valid_utf8(material.name) || !valid_material(material, model.images.size(), slots))
            return false;
    }
    for (const auto& image : model.images) {
        if ((image.mime_type != "image/png" && image.mime_type != "image/jpeg") || !image.width ||
            !image.height || image.width > 65535 || image.height > 65535 ||
            std::uint64_t{image.width} * image.height > raster_bytes / 4)
            return false;
        raster_bytes -= std::size_t{image.width} * image.height * 4;
    }
    return valid_hierarchy(model) && valid_deformation(model) &&
           valid_vrm(model, pending_trs_clips.value_or(model.clips.size()));
}

class Writer {
public:
    void word(std::uint32_t value)
    {
        if (overflow || bytes.size() > max_artifact_bytes - 4) {
            overflow = true;
            return;
        }
        for (unsigned shift = 0; shift < 32; shift += 8)
            bytes.push_back(static_cast<std::byte>((value >> shift) & 0xff));
    }
    void number(float value) { word(std::bit_cast<std::uint32_t>(value)); }
    template<class Range> void numbers(const Range& values)
    {
        for (const auto value : values)
            number(value);
    }
    void optional(std::optional<std::uint32_t> value) { word(value.value_or(absent)); }
    void size(std::size_t value)
    {
        if (value >= absent) {
            overflow = true;
            return;
        }
        word(static_cast<std::uint32_t>(value));
    }
    void blob(std::span<const std::byte> value)
    {
        size(value.size());
        if (overflow || value.size() > max_artifact_bytes - bytes.size()) {
            overflow = true;
            return;
        }
        bytes.insert(bytes.end(), value.begin(), value.end());
    }
    void string(std::string_view value) { blob(std::as_bytes(std::span(value))); }
    void words(const std::vector<std::uint32_t>& values)
    {
        size(values.size());
        for (const auto value : values)
            word(value);
    }
    std::vector<std::byte> bytes;
    bool overflow = false;
};

class Reader {
public:
    explicit Reader(std::span<const std::byte> bytes) : m_bytes(bytes) {}
    std::uint32_t word()
    {
        if (m_bytes.size() < 4) {
            ok = false;
            return 0;
        }
        std::uint32_t result = 0;
        for (unsigned i = 0; i < 4; ++i)
            result |= std::to_integer<std::uint32_t>(m_bytes[i]) << (i * 8);
        m_bytes = m_bytes.subspan(4);
        return result;
    }
    float number()
    {
        const auto value = std::bit_cast<float>(word());
        ok = ok && std::isfinite(value);
        return value;
    }
    template<class Range> void numbers(Range& values)
    {
        for (auto& value : values)
            value = number();
    }
    std::optional<std::uint32_t> optional()
    {
        const auto value = word();
        return value == absent ? std::nullopt : std::optional{value};
    }
    bool boolean()
    {
        const auto value = word();
        ok = ok && value <= 1;
        return value == 1;
    }
    template<class E> E enumeration(E last)
    {
        const auto value = word();
        ok = ok && value <= static_cast<std::uint32_t>(last);
        return static_cast<E>(value);
    }
    std::size_t count(std::size_t minimum_bytes, std::size_t limit = absent)
    {
        const auto value = word();
        if (!ok || value > limit || value > m_bytes.size() / minimum_bytes) {
            ok = false;
            return 0;
        }
        return value;
    }
    std::span<const std::byte> blob(std::size_t limit = max_artifact_bytes)
    {
        const auto length = count(1, limit);
        if (!ok)
            return {};
        auto result = m_bytes.first(length);
        m_bytes = m_bytes.subspan(length);
        return result;
    }
    std::string string()
    {
        const auto value = blob();
        if (value.empty())
            return {};
        return {reinterpret_cast<const char*>(value.data()), value.size()};
    }
    std::vector<std::uint32_t> words(std::size_t limit = absent)
    {
        std::vector<std::uint32_t> values(count(4, limit));
        for (auto& value : values)
            value = word();
        return values;
    }
    [[nodiscard]] bool done() const { return ok && m_bytes.empty(); }
    bool ok = true;

private:
    std::span<const std::byte> m_bytes;
};

// The humanoid tail is mandatory even for ordinary glTFs, so no historical
// V1 payload can be mistaken for a current artifact.
void write_vec(Writer& writer, Vec3 value)
{
    writer.numbers(std::array{value.x, value.y, value.z});
}
void write_vec(Writer& writer, Vec2 value) { writer.numbers(std::array{value.x, value.y}); }
Vec3 read_vec3(Reader& reader) { return {reader.number(), reader.number(), reader.number()}; }
Vec2 read_vec2(Reader& reader) { return {reader.number(), reader.number()}; }

void write_quaternion(Writer& writer, Quaternion value)
{
    writer.numbers(std::array{value.x, value.y, value.z, value.w});
}
Quaternion read_quaternion(Reader& reader)
{
    return {reader.number(), reader.number(), reader.number(), reader.number()};
}

void write_texture(Writer& writer, const std::optional<PreparedModelTextureSlot>& texture)
{
    writer.word(texture.has_value());
    if (!texture)
        return;
    const auto& slot = *texture;
    writer.word(slot.image);
    writer.word(static_cast<std::uint32_t>(slot.wrap_u));
    writer.word(static_cast<std::uint32_t>(slot.wrap_v));
    writer.word(static_cast<std::uint32_t>(slot.min_filter));
    writer.word(static_cast<std::uint32_t>(slot.mag_filter));
    writer.word(static_cast<std::uint32_t>(slot.mip_filter));
    writer.numbers(slot.offset);
    writer.numbers(slot.scale);
    writer.number(slot.rotation);
}

std::optional<PreparedModelTextureSlot> read_texture(Reader& reader, std::size_t& slots)
{
    if (!reader.boolean())
        return {};
    if (++slots > model_limits::texture_slots) {
        reader.ok = false;
        return {};
    }
    PreparedModelTextureSlot slot{};
    slot.image = reader.word();
    slot.wrap_u = reader.enumeration(ModelWrap::MirroredRepeat);
    slot.wrap_v = reader.enumeration(ModelWrap::MirroredRepeat);
    slot.min_filter = reader.enumeration(ModelFilter::Linear);
    slot.mag_filter = reader.enumeration(ModelFilter::Linear);
    slot.mip_filter = reader.enumeration(ModelMipFilter::Linear);
    reader.numbers(slot.offset);
    reader.numbers(slot.scale);
    slot.rotation = reader.number();
    return slot;
}

void write_mtoon(Writer& writer, const PreparedModelMToon& toon)
{
    writer.word(toon.transparent_with_z_write);
    writer.word(std::bit_cast<std::uint32_t>(toon.render_queue_offset));
    write_vec(writer, toon.shade_color);
    writer.number(toon.shading_shift);
    writer.number(toon.shading_shift_texture_scale);
    writer.number(toon.shading_toony);
    writer.number(toon.gi_equalization);
    write_vec(writer, toon.matcap_factor);
    write_vec(writer, toon.parametric_rim_color);
    writer.number(toon.rim_lighting_mix);
    writer.number(toon.parametric_rim_fresnel_power);
    writer.number(toon.parametric_rim_lift);
    writer.word(static_cast<std::uint32_t>(toon.outline_mode));
    writer.number(toon.outline_width);
    write_vec(writer, toon.outline_color);
    writer.number(toon.outline_lighting_mix);
    writer.number(toon.uv_animation_scroll_x);
    writer.number(toon.uv_animation_scroll_y);
    writer.number(toon.uv_animation_rotation);
    for (const auto member : PreparedModelMToon::texture_members)
        write_texture(writer, toon.*member);
}
PreparedModelMToon read_mtoon(Reader& reader, std::size_t& slots)
{
    PreparedModelMToon toon;
    toon.transparent_with_z_write = reader.boolean();
    toon.render_queue_offset = std::bit_cast<std::int32_t>(reader.word());
    toon.shade_color = read_vec3(reader);
    toon.shading_shift = reader.number();
    toon.shading_shift_texture_scale = reader.number();
    toon.shading_toony = reader.number();
    toon.gi_equalization = reader.number();
    toon.matcap_factor = read_vec3(reader);
    toon.parametric_rim_color = read_vec3(reader);
    toon.rim_lighting_mix = reader.number();
    toon.parametric_rim_fresnel_power = reader.number();
    toon.parametric_rim_lift = reader.number();
    toon.outline_mode = reader.enumeration(ModelMToonOutlineMode::ScreenCoordinates);
    toon.outline_width = reader.number();
    toon.outline_color = read_vec3(reader);
    toon.outline_lighting_mix = reader.number();
    toon.uv_animation_scroll_x = reader.number();
    toon.uv_animation_scroll_y = reader.number();
    toon.uv_animation_rotation = reader.number();
    for (const auto member : PreparedModelMToon::texture_members)
        toon.*member = read_texture(reader, slots);
    return toon;
}
void write_rig(Writer& writer, const PreparedHumanoidRig& rig)
{
    writer.number(rig.rest_hips_height);
    writer.size(rig.bones.size());
    for (const auto& [name, bone] : rig.bones) {
        writer.string(name);
        writer.word(bone.node);
        write_quaternion(writer, bone.rest_local_orientation);
        write_quaternion(writer, bone.rest_world_orientation);
    }
}
PreparedHumanoidRig read_rig(Reader& reader)
{
    PreparedHumanoidRig rig;
    rig.rest_hips_height = reader.number();
    const auto count = reader.count(40, model_limits::humanoid_bones);
    for (std::size_t i = 0; i < count && reader.ok; ++i) {
        auto name = reader.string();
        PreparedHumanoidBone bone{reader.word(), read_quaternion(reader), read_quaternion(reader)};
        if (!rig.bones.emplace(std::move(name), bone).second)
            reader.ok = false;
    }
    return rig;
}
void write_meta(Writer& writer, const PreparedVrmMeta& meta)
{
    writer.string(meta.name);
    writer.string(meta.version);
    writer.string(meta.copyright_information);
    writer.string(meta.contact_information);
    writer.string(meta.third_party_licenses);
    writer.string(meta.license_url);
    writer.string(meta.avatar_permission);
    writer.string(meta.commercial_usage);
    writer.string(meta.credit_notation);
    writer.string(meta.modification);
    writer.string(meta.other_license_url);
    for (const auto* values : {&meta.authors, &meta.references}) {
        writer.size(values->size());
        for (const auto& value : *values)
            writer.string(value);
    }
    writer.optional(meta.thumbnail_image);
    writer.word(meta.allow_excessively_violent_usage);
    writer.word(meta.allow_excessively_sexual_usage);
    writer.word(meta.allow_political_or_religious_usage);
    writer.word(meta.allow_antisocial_or_hate_usage);
    writer.word(meta.allow_redistribution);
}
PreparedVrmMeta read_meta(Reader& reader)
{
    PreparedVrmMeta meta;
    meta.name = reader.string();
    meta.version = reader.string();
    meta.copyright_information = reader.string();
    meta.contact_information = reader.string();
    meta.third_party_licenses = reader.string();
    meta.license_url = reader.string();
    meta.avatar_permission = reader.string();
    meta.commercial_usage = reader.string();
    meta.credit_notation = reader.string();
    meta.modification = reader.string();
    meta.other_license_url = reader.string();
    for (auto* values : {&meta.authors, &meta.references}) {
        const auto count = reader.count(4);
        for (std::size_t i = 0; i < count && reader.ok; ++i)
            values->push_back(reader.string());
    }
    meta.thumbnail_image = reader.optional();
    meta.allow_excessively_violent_usage = reader.boolean();
    meta.allow_excessively_sexual_usage = reader.boolean();
    meta.allow_political_or_religious_usage = reader.boolean();
    meta.allow_antisocial_or_hate_usage = reader.boolean();
    meta.allow_redistribution = reader.boolean();
    return meta;
}
void write_vrm(Writer& writer, const PreparedVrm& vrm)
{
    write_rig(writer, vrm.humanoid);
    write_meta(writer, vrm.meta);
    writer.size(vrm.expressions.size());
    for (const auto& [name, expression] : vrm.expressions) {
        writer.string(name);
        writer.word(expression.is_binary);
        writer.word(static_cast<std::uint32_t>(expression.override_blink));
        writer.word(static_cast<std::uint32_t>(expression.override_look_at));
        writer.word(static_cast<std::uint32_t>(expression.override_mouth));
        writer.size(expression.morph_binds.size());
        for (const auto& bind : expression.morph_binds) {
            writer.word(bind.node);
            writer.word(bind.target);
            writer.number(bind.weight);
        }
        writer.size(expression.color_binds.size());
        for (const auto& bind : expression.color_binds) {
            writer.word(bind.material);
            writer.word(static_cast<std::uint32_t>(bind.type));
            writer.numbers(bind.target_value);
        }
        writer.size(expression.texture_binds.size());
        for (const auto& bind : expression.texture_binds) {
            writer.word(bind.material);
            write_vec(writer, bind.scale);
            write_vec(writer, bind.offset);
        }
    }
    writer.word(vrm.look_at.has_value());
    if (vrm.look_at) {
        const auto& look = *vrm.look_at;
        write_vec(writer, look.offset_from_head);
        writer.word(static_cast<std::uint32_t>(look.type));
        for (const auto* range : {&look.horizontal_inner, &look.horizontal_outer,
                                  &look.vertical_down, &look.vertical_up}) {
            writer.number(range->input_max_degrees);
            writer.number(range->output_scale);
        }
    }
}
PreparedVrm read_vrm(Reader& reader)
{
    PreparedVrm vrm;
    vrm.humanoid = read_rig(reader);
    vrm.meta = read_meta(reader);
    const auto expressions = reader.count(32);
    for (std::size_t i = 0; i < expressions && reader.ok; ++i) {
        auto name = reader.string();
        PreparedVrmExpression expression;
        expression.is_binary = reader.boolean();
        expression.override_blink = reader.enumeration(ModelExpressionOverride::Blend);
        expression.override_look_at = reader.enumeration(ModelExpressionOverride::Blend);
        expression.override_mouth = reader.enumeration(ModelExpressionOverride::Blend);
        const auto morphs = reader.count(12);
        for (std::size_t j = 0; j < morphs && reader.ok; ++j)
            expression.morph_binds.push_back({reader.word(), reader.word(), reader.number()});
        const auto colors = reader.count(24);
        for (std::size_t j = 0; j < colors && reader.ok; ++j) {
            PreparedExpressionColorBind bind;
            bind.material = reader.word();
            bind.type = reader.enumeration(ModelExpressionColor::OutlineColor);
            reader.numbers(bind.target_value);
            expression.color_binds.push_back(bind);
        }
        const auto textures = reader.count(20);
        for (std::size_t j = 0; j < textures && reader.ok; ++j)
            expression.texture_binds.push_back(
                {reader.word(), read_vec2(reader), read_vec2(reader)});
        if (!vrm.expressions.emplace(std::move(name), std::move(expression)).second)
            reader.ok = false;
    }
    if (reader.boolean()) {
        auto& look = vrm.look_at.emplace();
        look.offset_from_head = read_vec3(reader);
        look.type = reader.enumeration(ModelLookAtType::Expression);
        for (auto* range : {&look.horizontal_inner, &look.horizontal_outer, &look.vertical_down,
                            &look.vertical_up}) {
            range->input_max_degrees = reader.number();
            range->output_scale = reader.number();
        }
    }
    return vrm;
}
void write_vrma(Writer& writer, const PreparedVrma& vrma)
{
    write_rig(writer, vrma.humanoid);
    writer.size(vrma.clips.size());
    for (const auto& clip : vrma.clips) {
        writer.string(clip.name);
        writer.number(clip.duration);
        writer.optional(clip.model_clip);
        writer.size(clip.expressions.size());
        for (const auto& track : clip.expressions) {
            writer.string(track.expression);
            writer.word(static_cast<std::uint32_t>(track.interpolation));
            writer.size(track.keys.size());
            for (const auto& key : track.keys)
                writer.numbers(std::array{key.time, key.value, key.in_tangent, key.out_tangent});
        }
        writer.word(clip.look_at.has_value());
        if (clip.look_at) {
            const auto& track = *clip.look_at;
            writer.word(static_cast<std::uint32_t>(track.interpolation));
            writer.size(track.keys.size());
            for (const auto& key : track.keys) {
                writer.number(key.time);
                write_quaternion(writer, key.value);
                writer.numbers(key.in_tangent);
                writer.numbers(key.out_tangent);
            }
        }
    }
}
PreparedVrma read_vrma(Reader& reader)
{
    PreparedVrma vrma;
    vrma.humanoid = read_rig(reader);
    const auto clips = reader.count(20, model_limits::clips);
    for (std::size_t i = 0; i < clips && reader.ok; ++i) {
        auto& clip = vrma.clips.emplace_back();
        clip.name = reader.string();
        clip.duration = reader.number();
        clip.model_clip = reader.optional();
        const auto tracks = reader.count(12);
        for (std::size_t j = 0; j < tracks && reader.ok; ++j) {
            auto& track = clip.expressions.emplace_back();
            track.expression = reader.string();
            track.interpolation = reader.enumeration(ModelMorphInterpolation::CubicSpline);
            const auto keys = reader.count(16, model_limits::channel_keys);
            for (std::size_t k = 0; k < keys && reader.ok; ++k)
                track.keys.push_back(
                    {reader.number(), reader.number(), reader.number(), reader.number()});
        }
        if (reader.boolean()) {
            auto& track = clip.look_at.emplace();
            track.interpolation = reader.enumeration(ModelMorphInterpolation::CubicSpline);
            const auto keys = reader.count(52, model_limits::channel_keys);
            for (std::size_t k = 0; k < keys && reader.ok; ++k) {
                auto& key = track.keys.emplace_back();
                key.time = reader.number();
                key.value = read_quaternion(reader);
                reader.numbers(key.in_tangent);
                reader.numbers(key.out_tangent);
            }
        }
    }
    return vrma;
}
void write_springs(Writer& writer, const PreparedSpringBones& bones)
{
    writer.size(bones.colliders.size());
    for (const auto& collider : bones.colliders) {
        writer.word(collider.node);
        writer.word(static_cast<std::uint32_t>(collider.type));
        write_vec(writer, collider.offset);
        writer.number(collider.radius);
        write_vec(writer, collider.tail);
        write_vec(writer, collider.normal);
        writer.word(collider.inside);
    }
    writer.size(bones.collider_groups.size());
    for (const auto& group : bones.collider_groups) {
        writer.string(group.name);
        writer.words(group.colliders);
    }
    writer.size(bones.springs.size());
    for (const auto& spring : bones.springs) {
        writer.string(spring.name);
        writer.optional(spring.center);
        writer.words(spring.collider_groups);
        writer.size(spring.joints.size());
        for (const auto& joint : spring.joints) {
            writer.word(joint.node);
            writer.number(joint.hit_radius);
            writer.number(joint.stiffness);
            writer.number(joint.gravity_power);
            write_vec(writer, joint.gravity_direction);
            writer.number(joint.drag_force);
        }
    }
}
PreparedSpringBones read_springs(Reader& reader)
{
    PreparedSpringBones bones;
    const auto colliders = reader.count(52, model_limits::spring_colliders);
    for (std::size_t i = 0; i < colliders && reader.ok; ++i) {
        auto& collider = bones.colliders.emplace_back();
        collider.node = reader.word();
        collider.type = reader.enumeration(ModelSpringColliderType::Plane);
        collider.offset = read_vec3(reader);
        collider.radius = reader.number();
        collider.tail = read_vec3(reader);
        collider.normal = read_vec3(reader);
        collider.inside = reader.boolean();
    }
    const auto groups = reader.count(8, model_limits::spring_collider_groups);
    for (std::size_t i = 0; i < groups && reader.ok; ++i)
        bones.collider_groups.push_back(
            {reader.string(), reader.words(model_limits::spring_colliders)});
    const auto springs = reader.count(16, model_limits::springs);
    std::size_t remaining = model_limits::spring_joints;
    for (std::size_t i = 0; i < springs && reader.ok; ++i) {
        auto& spring = bones.springs.emplace_back();
        spring.name = reader.string();
        spring.center = reader.optional();
        spring.collider_groups = reader.words(model_limits::spring_collider_groups);
        const auto joints = reader.count(32, remaining);
        remaining -= joints;
        for (std::size_t j = 0; j < joints && reader.ok; ++j)
            spring.joints.push_back({reader.word(), reader.number(), reader.number(),
                                     reader.number(), read_vec3(reader), reader.number()});
    }
    return bones;
}
void write_humanoid_tail(Writer& writer, const PreparedModel& model)
{
    writer.word(model.animation_only);
    writer.word(model.vrm.has_value());
    if (model.vrm)
        write_vrm(writer, *model.vrm);
    writer.word(model.vrma.has_value());
    if (model.vrma)
        write_vrma(writer, *model.vrma);
    writer.word(model.spring_bones.has_value());
    if (model.spring_bones)
        write_springs(writer, *model.spring_bones);
    writer.size(model.constraints.size());
    for (const auto& constraint : model.constraints) {
        writer.word(constraint.node);
        writer.word(constraint.source);
        writer.word(static_cast<std::uint32_t>(constraint.type));
        writer.word(static_cast<std::uint32_t>(constraint.axis));
        writer.number(constraint.weight);
    }
}
void read_humanoid_tail(Reader& reader, PreparedModel& model)
{
    model.animation_only = reader.boolean();
    if (reader.boolean())
        model.vrm = read_vrm(reader);
    if (reader.boolean())
        model.vrma = read_vrma(reader);
    if (reader.boolean())
        model.spring_bones = read_springs(reader);
    const auto constraints = reader.count(20, model_limits::constraints);
    for (std::size_t i = 0; i < constraints && reader.ok; ++i)
        model.constraints.push_back(
            {reader.word(), reader.word(), reader.enumeration(ModelConstraintType::Rotation),
             reader.enumeration(ModelConstraintAxis::NegativeZ), reader.number()});
}
} // namespace

std::optional<ModelImageInfo> inspect_model_image_header(std::span<const std::byte> bytes,
                                                         std::string_view mime_type)
{
    const auto info = mime_type == "image/png"    ? png_header(bytes)
                      : mime_type == "image/jpeg" ? jpeg_header(bytes)
                                                  : std::nullopt;
    if (!info || info->width == 0 || info->height == 0 || info->width > 65535 ||
        info->height > 65535 ||
        std::uint64_t{info->width} * info->height > model_decoded_image_bytes / 4)
        return {};
    return info;
}

DiagnosticResult<std::vector<std::byte>> encode_prepared_model(const PreparedModel& model)
{
    using Output = DiagnosticResult<std::vector<std::byte>>;
    if (!valid_model(model))
        return Output::failure(malformed("Invalid model structure or resource budget."));
    Writer writer;
    writer.word(magic);
    writer.word(prepared_model_version);
    writer.word(humanoid_layout);
    writer.optional(model.default_scene);
    writer.size(model.scenes.size());
    for (const auto& scene : model.scenes) {
        writer.string(scene.name);
        writer.words(scene.roots);
    }
    writer.size(model.nodes.size());
    for (const auto& node : model.nodes) {
        writer.string(node.name);
        writer.numbers(node.local);
        writer.word(node.rest_trs.has_value());
        if (node.rest_trs) {
            const auto& rest = *node.rest_trs;
            writer.numbers(std::array{rest.position.x, rest.position.y, rest.position.z,
                                      rest.rotation.x, rest.rotation.y, rest.rotation.z,
                                      rest.rotation.w, rest.scale.x, rest.scale.y, rest.scale.z});
        }
        writer.optional(node.mesh);
        writer.words(node.children);
        writer.optional(node.skin);
        writer.size(node.morph_weights.size());
        writer.numbers(node.morph_weights);
        writer.size(node.joint_envelopes.size());
        for (const auto& envelope : node.joint_envelopes) {
            writer.word(envelope.joint);
            writer.numbers(envelope.rest.min);
            writer.numbers(envelope.rest.max);
            writer.size(envelope.morph_deltas.size());
            for (const auto& [target, bounds] : envelope.morph_deltas) {
                writer.word(target);
                writer.numbers(bounds.min);
                writer.numbers(bounds.max);
            }
        }
    }
    writer.size(model.skins.size());
    for (const auto& skin : model.skins) {
        writer.string(skin.name);
        writer.size(skin.joints.size());
        for (const auto& joint : skin.joints) {
            writer.word(joint.node);
            writer.numbers(joint.inverse_bind);
        }
    }
    writer.size(model.meshes.size());
    for (const auto& mesh : model.meshes) {
        writer.size(mesh.morph_targets.size());
        for (const auto& target : mesh.morph_targets) {
            writer.string(target.name);
            writer.number(target.default_weight);
            writer.word(target.position_deltas.has_value());
            if (target.position_deltas) {
                writer.numbers(target.position_deltas->min);
                writer.numbers(target.position_deltas->max);
            }
        }
        writer.size(mesh.primitives.size());
        for (const auto& primitive : mesh.primitives) {
            writer.optional(primitive.material);
            writer.word(primitive.has_skin_weights);
            writer.size(primitive.vertices.size());
            for (const auto& vertex : primitive.vertices) {
                writer.numbers(vertex.position);
                writer.numbers(vertex.normal);
                writer.numbers(vertex.tangent);
                writer.numbers(vertex.uv);
                writer.numbers(vertex.color);
                std::uint32_t packed = 0;
                for (std::size_t j = 0; j < 4; ++j)
                    packed |= std::uint32_t{vertex.joints[j]} << (8 * j);
                writer.word(packed);
                writer.numbers(vertex.weights);
            }
            writer.words(primitive.indices);
            for (const auto& target : primitive.morph_deltas) {
                writer.size(target.size());
                for (const auto& delta : target) {
                    writer.word(delta.vertex);
                    writer.numbers(delta.position);
                    writer.word((delta.normal ? 1u : 0u) | (delta.tangent ? 2u : 0u));
                    if (delta.normal)
                        writer.numbers(*delta.normal);
                    if (delta.tangent)
                        writer.numbers(*delta.tangent);
                }
            }
            writer.blob(std::as_bytes(std::span(primitive.mouth_mask)));
        }
    }
    writer.size(model.materials.size());
    for (const auto& material : model.materials) {
        writer.string(material.name);
        writer.numbers(material.base_color);
        writer.word(static_cast<std::uint32_t>(material.alpha_mode));
        writer.number(material.alpha_cutoff);
        writer.word(material.double_sided);
        writer.word(material.unlit);
        writer.number(material.metallic_factor);
        writer.number(material.roughness_factor);
        writer.number(material.normal_scale);
        writer.number(material.occlusion_strength);
        writer.numbers(material.emissive_factor);
        for (const auto channel : model_texture_channels)
            write_texture(writer, material.texture(channel));
        writer.word(material.mtoon.has_value());
        if (material.mtoon)
            write_mtoon(writer, *material.mtoon);
    }
    writer.size(model.images.size());
    for (const auto& image : model.images) {
        writer.string(image.mime_type);
        writer.word(image.width);
        writer.word(image.height);
    }
    writer.size(model.clips.size());
    for (const auto& clip : model.clips)
        writer.blob(clip);
    write_humanoid_tail(writer, model);
    if (writer.overflow || writer.bytes.size() > max_artifact_bytes)
        return Output::failure(malformed("Prepared model exceeds artifact byte budget."));
    return Output::success(std::move(writer.bytes));
}

bool validate_prepared_vrma_source(const PreparedModel& model, std::size_t pending_trs_clips)
{
    return model.animation_only && model.vrma && model.clips.empty() &&
           pending_trs_clips <= model_limits::clips && valid_model(model, pending_trs_clips);
}

bool prepared_model_has_current_layout(std::span<const std::byte> bytes)
{
    Reader reader(bytes);
    return reader.word() == magic && reader.word() == prepared_model_version &&
           reader.word() == humanoid_layout && reader.ok;
}

DiagnosticResult<PreparedModel> decode_prepared_model(std::span<const std::byte> bytes)
{
    using Output = DiagnosticResult<PreparedModel>;
    if (bytes.size() > max_artifact_bytes)
        return Output::failure(malformed("Prepared model exceeds artifact byte budget."));
    Reader reader(bytes);
    if (reader.word() != magic || reader.word() != prepared_model_version ||
        reader.word() != humanoid_layout)
        return Output::failure(malformed("Invalid prepared model magic, version or layout."));
    PreparedModel model;
    model.default_scene = reader.optional();
    const auto scenes = reader.count(8);
    if (scenes > model_limits::asset_scenes)
        return Output::failure(malformed("Prepared Model asset scene budget exceeded."));
    for (std::size_t i = 0; i < scenes && reader.ok; ++i) {
        auto& scene = model.scenes.emplace_back();
        scene.name = reader.string();
        scene.roots = reader.words(model_limits::scene_nodes);
        if (!reader.ok)
            break;
    }
    const auto nodes = reader.count(92);
    if (nodes > model_limits::asset_nodes)
        return Output::failure(malformed("Prepared Model asset node budget exceeded."));
    for (std::size_t i = 0; i < nodes && reader.ok; ++i) {
        auto& node = model.nodes.emplace_back();
        node.name = reader.string();
        reader.numbers(node.local);
        if (reader.boolean()) {
            node.rest_trs = Transform{
                .position = {reader.number(), reader.number(), reader.number()},
                .rotation = {reader.number(), reader.number(), reader.number(), reader.number()},
                .scale = {reader.number(), reader.number(), reader.number()}};
        }
        node.mesh = reader.optional();
        node.children = reader.words();
        node.skin = reader.optional();
        node.morph_weights.resize(reader.count(4, model_limits::morph_targets));
        reader.numbers(node.morph_weights);
        const auto envelopes = reader.count(32, model_limits::skin_joints);
        for (std::size_t j = 0; j < envelopes && reader.ok; ++j) {
            auto& envelope = node.joint_envelopes.emplace_back();
            envelope.joint = reader.word();
            reader.numbers(envelope.rest.min);
            reader.numbers(envelope.rest.max);
            const auto targets = reader.count(28, model_limits::morph_targets);
            for (std::size_t k = 0; k < targets && reader.ok; ++k) {
                const auto target = reader.word();
                PreparedModelBounds bounds;
                reader.numbers(bounds.min);
                reader.numbers(bounds.max);
                if (!envelope.morph_deltas.emplace(target, bounds).second)
                    reader.ok = false;
            }
        }
        if (!reader.ok)
            break;
    }
    const auto skins = reader.count(8, model_limits::skins);
    for (std::size_t i = 0; i < skins && reader.ok; ++i) {
        auto& skin = model.skins.emplace_back();
        skin.name = reader.string();
        const auto joints = reader.count(68, model_limits::skin_joints);
        for (std::size_t j = 0; j < joints && reader.ok; ++j) {
            auto& joint = skin.joints.emplace_back();
            joint.node = reader.word();
            reader.numbers(joint.inverse_bind);
            if (joint.node >= model.nodes.size() || !inverse_affine(joint.inverse_bind))
                reader.ok = false;
        }
    }
    std::size_t remaining_vertices = model_limits::vertices;
    std::size_t remaining_indices = model_limits::indices;
    std::size_t remaining_deltas = model_limits::sparse_morph_deltas;
    // Every mesh has at least one nonempty primitive.
    const auto meshes = reader.count(8 + 20 + 84 + 12, model_limits::vertices);
    for (std::size_t i = 0; i < meshes && reader.ok; ++i) {
        auto& mesh = model.meshes.emplace_back();
        const auto targets = reader.count(12, model_limits::morph_targets);
        for (std::size_t j = 0; j < targets && reader.ok; ++j) {
            auto& target = mesh.morph_targets.emplace_back();
            target.name = reader.string();
            target.default_weight = reader.number();
            if (reader.boolean()) {
                auto& bounds = target.position_deltas.emplace();
                reader.numbers(bounds.min);
                reader.numbers(bounds.max);
            }
        }
        const auto primitives = reader.count(20 + 84 + 12, remaining_vertices);
        for (std::size_t j = 0; j < primitives && reader.ok; ++j) {
            auto& primitive = mesh.primitives.emplace_back();
            primitive.material = reader.optional();
            primitive.has_skin_weights = reader.boolean();
            const auto vertices = reader.count(
                84, std::min<std::size_t>(remaining_vertices, model_limits::primitive_vertices));
            remaining_vertices -= vertices;
            primitive.vertices.resize(vertices);
            for (auto& vertex : primitive.vertices) {
                reader.numbers(vertex.position);
                reader.numbers(vertex.normal);
                reader.numbers(vertex.tangent);
                reader.numbers(vertex.uv);
                reader.numbers(vertex.color);
                const auto packed = reader.word();
                for (std::size_t k = 0; k < 4; ++k)
                    vertex.joints[k] = static_cast<std::uint8_t>(packed >> (8 * k));
                reader.numbers(vertex.weights);
            }
            primitive.indices = reader.words(remaining_indices);
            remaining_indices -= primitive.indices.size();
            for (std::size_t k = 0; k < targets && reader.ok; ++k) {
                auto& target = primitive.morph_deltas.emplace_back();
                const auto deltas = reader.count(20, std::min(remaining_deltas, vertices));
                remaining_deltas -= deltas;
                for (std::size_t d = 0; d < deltas && reader.ok; ++d) {
                    PreparedModelMorphDelta delta{};
                    delta.vertex = reader.word();
                    reader.numbers(delta.position);
                    const auto flags = reader.word();
                    if (flags > 3 || delta.vertex >= vertices ||
                        (!target.empty() && target.back().vertex >= delta.vertex)) {
                        reader.ok = false;
                        break;
                    }
                    if (flags & 1)
                        reader.numbers(delta.normal.emplace());
                    if (flags & 2)
                        reader.numbers(delta.tangent.emplace());
                    if (reader.ok)
                        target.push_back(delta);
                }
            }
            const auto mask = reader.blob(vertices);
            primitive.mouth_mask.resize(mask.size());
            std::ranges::transform(mask, primitive.mouth_mask.begin(), [](std::byte coverage) {
                return std::to_integer<std::uint8_t>(coverage);
            });
            if (!reader.ok)
                break;
        }
        if (!reader.ok)
            break;
    }
    const auto materials = reader.count(84);
    std::size_t slots = 0;
    for (std::size_t i = 0; i < materials && reader.ok; ++i) {
        auto& material = model.materials.emplace_back();
        material.name = reader.string();
        reader.numbers(material.base_color);
        material.alpha_mode = reader.enumeration(ModelAlphaMode::Blend);
        material.alpha_cutoff = reader.number();
        material.double_sided = reader.boolean();
        material.unlit = reader.boolean();
        material.metallic_factor = reader.number();
        material.roughness_factor = reader.number();
        material.normal_scale = reader.number();
        material.occlusion_strength = reader.number();
        reader.numbers(material.emissive_factor);
        for (const auto channel : model_texture_channels)
            material.texture(channel) = read_texture(reader, slots);
        if (reader.boolean())
            material.mtoon = read_mtoon(reader, slots);
        if (!reader.ok)
            break;
    }
    const auto images = reader.count(21);
    for (std::size_t i = 0; i < images && reader.ok; ++i) {
        auto& image = model.images.emplace_back();
        image.mime_type = reader.string();
        image.width = reader.word();
        image.height = reader.word();
        if (!reader.ok)
            break;
    }
    const auto clips = reader.count(4, model_limits::clips);
    for (size_t i = 0; i < clips && reader.ok; ++i) {
        auto clip = reader.blob(model_limits::source_bytes);
        if (!reader.ok || !inspect_model_clip(clip, model.nodes.size(), &model))
            return Output::failure(malformed("Malformed or missing Model clip data."));
        model.clips.emplace_back(clip.begin(), clip.end());
    }
    read_humanoid_tail(reader, model);
    if (!reader.done() || !valid_model(model))
        return Output::failure(malformed("Malformed, truncated or over-budget prepared model."));
    return Output::success(std::move(model));
}

} // namespace noveltea::core
