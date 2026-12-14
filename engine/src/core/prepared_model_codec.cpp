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
constexpr std::uint32_t magic = 0x4d50544e;              // NTPM in little endian
constexpr std::uint32_t deformation_layout = 0x4645444e; // NDEF in little endian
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
        if (++slots > model_limits::texture_slots || slot.image >= image_count ||
            !valid_enum(slot.wrap_u, ModelWrap::MirroredRepeat) ||
            !valid_enum(slot.wrap_v, ModelWrap::MirroredRepeat) ||
            !valid_enum(slot.min_filter, ModelFilter::Linear) ||
            !valid_enum(slot.mag_filter, ModelFilter::Linear) ||
            !valid_enum(slot.mip_filter, ModelMipFilter::Linear) || !finite(slot.offset) ||
            !finite(slot.scale) || !std::isfinite(slot.rotation))
            return false;
    }
    return true;
}

// Check the tree without recursion, including nodes outside the selected scenes.
bool valid_hierarchy(const PreparedModel& model)
{
    if (model.scenes.empty() || !valid_index(model.default_scene, model.scenes.size()))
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

bool valid_model(const PreparedModel& model)
{
    if (model.nodes.size() > model_limits::asset_nodes ||
        model.scenes.size() > model_limits::asset_scenes || model.meshes.size() >= absent ||
        model.materials.size() >= absent || model.images.size() >= absent)
        return false;
    if (model.clips.size() > model_limits::clips)
        return false;
    for (const auto& clip : model.clips)
        if (!inspect_model_clip(clip, model.nodes.size(), std::span(model.meshes)))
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
                primitive.morph_deltas.size() != mesh.morph_targets.size())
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
    return valid_hierarchy(model) && valid_deformation(model);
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
    writer.word(deformation_layout);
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
        for (const auto channel : model_texture_channels) {
            const auto& texture = material.texture(channel);
            writer.word(texture.has_value());
            if (!texture)
                continue;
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
    if (writer.overflow || writer.bytes.size() > max_artifact_bytes)
        return Output::failure(malformed("Prepared model exceeds artifact byte budget."));
    return Output::success(std::move(writer.bytes));
}

DiagnosticResult<PreparedModel> decode_prepared_model(std::span<const std::byte> bytes)
{
    using Output = DiagnosticResult<PreparedModel>;
    if (bytes.size() > max_artifact_bytes)
        return Output::failure(malformed("Prepared model exceeds artifact byte budget."));
    Reader reader(bytes);
    if (reader.word() != magic || reader.word() != prepared_model_version ||
        reader.word() != deformation_layout)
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
    const auto meshes = reader.count(8 + 16 + 84 + 12, model_limits::vertices);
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
        const auto primitives = reader.count(16 + 84 + 12, remaining_vertices);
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
        for (const auto channel : model_texture_channels) {
            if (!reader.boolean())
                continue;
            if (++slots > model_limits::texture_slots) {
                reader.ok = false;
                break;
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
            material.texture(channel) = slot;
        }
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
        if (!reader.ok || !inspect_model_clip(clip, model.nodes.size(), std::span(model.meshes)))
            return Output::failure(malformed("Malformed or missing Model clip data."));
        model.clips.emplace_back(clip.begin(), clip.end());
    }
    if (!reader.done() || !valid_model(model))
        return Output::failure(malformed("Malformed, truncated or over-budget prepared model."));
    return Output::success(std::move(model));
}

} // namespace noveltea::core
