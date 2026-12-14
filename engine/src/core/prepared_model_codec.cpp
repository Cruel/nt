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
constexpr std::uint32_t magic = 0x4d50544e;      // NTPM in little endian
constexpr std::uint32_t pbr_layout = 0x5242504e; // NPBR in little endian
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
        if (!inspect_model_clip(clip, model.nodes.size()))
            return false;
    std::size_t vertices = 0, indices = 0, slots = 0;
    std::size_t raster_bytes = model_decoded_image_bytes;
    for (const auto& mesh : model.meshes) {
        if (mesh.primitives.empty())
            return false;
        for (const auto& primitive : mesh.primitives) {
            if (primitive.vertices.empty() ||
                primitive.vertices.size() > model_limits::primitive_vertices ||
                primitive.indices.empty() || primitive.indices.size() % 3 ||
                primitive.vertices.size() > model_limits::vertices - vertices ||
                primitive.indices.size() > model_limits::indices - indices ||
                !valid_index(primitive.material, model.materials.size()))
                return false;
            vertices += primitive.vertices.size();
            indices += primitive.indices.size();
            for (const auto& vertex : primitive.vertices) {
                if (!finite(vertex.position) || !finite(vertex.normal) || !finite(vertex.tangent) ||
                    (vertex.tangent[3] != 1 && vertex.tangent[3] != -1) || !finite(vertex.uv) ||
                    !finite(vertex.color))
                    return false;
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
    return valid_hierarchy(model);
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
    writer.word(pbr_layout);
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
    }
    writer.size(model.meshes.size());
    for (const auto& mesh : model.meshes) {
        writer.size(mesh.primitives.size());
        for (const auto& primitive : mesh.primitives) {
            writer.optional(primitive.material);
            writer.size(primitive.vertices.size());
            for (const auto& vertex : primitive.vertices) {
                writer.numbers(vertex.position);
                writer.numbers(vertex.normal);
                writer.numbers(vertex.tangent);
                writer.numbers(vertex.uv);
                writer.numbers(vertex.color);
            }
            writer.words(primitive.indices);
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
        reader.word() != pbr_layout)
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
    const auto nodes = reader.count(80);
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
        if (!reader.ok)
            break;
    }
    std::size_t remaining_vertices = model_limits::vertices;
    std::size_t remaining_indices = model_limits::indices;
    // Every mesh has at least one nonempty primitive.
    const auto meshes = reader.count(4 + 12 + 64 + 12, model_limits::vertices);
    for (std::size_t i = 0; i < meshes && reader.ok; ++i) {
        auto& mesh = model.meshes.emplace_back();
        const auto primitives = reader.count(12 + 64 + 12, remaining_vertices);
        for (std::size_t j = 0; j < primitives && reader.ok; ++j) {
            auto& primitive = mesh.primitives.emplace_back();
            primitive.material = reader.optional();
            const auto vertices = reader.count(
                64, std::min<std::size_t>(remaining_vertices, model_limits::primitive_vertices));
            remaining_vertices -= vertices;
            primitive.vertices.resize(vertices);
            for (auto& vertex : primitive.vertices) {
                reader.numbers(vertex.position);
                reader.numbers(vertex.normal);
                reader.numbers(vertex.tangent);
                reader.numbers(vertex.uv);
                reader.numbers(vertex.color);
            }
            primitive.indices = reader.words(remaining_indices);
            remaining_indices -= primitive.indices.size();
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
        if (!reader.ok || clip.empty())
            return Output::failure(malformed("Missing Model clip data."));
        model.clips.emplace_back(clip.begin(), clip.end());
    }
    if (!reader.done() || !valid_model(model))
        return Output::failure(malformed("Malformed, truncated or over-budget prepared model."));
    return Output::success(std::move(model));
}

} // namespace noveltea::core
