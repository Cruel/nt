#include "model_preparation.hpp"
#include "model_mouth_mask.hpp"
#include <noveltea/core/prepared_model_paths.hpp>

#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/prepared_model_codec.hpp>
#include <noveltea/core/json_access.hpp>
#include <noveltea/core/utf8_validation.hpp>

#include <cgltf.h>
#include <bimg/decode.h>
#include <bx/allocator.h>
#include <png.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>

namespace noveltea::authoring {
namespace {
using namespace core;
namespace fs = std::filesystem;

// Bound work/storage that can be amplified by shared source objects, rather
// than by the encoded file size alone. These are host metadata budgets.
constexpr std::size_t max_scene_memberships = 4 * 1024 * 1024;
constexpr std::size_t max_scene_clip_pairs = 1024 * 1024;
constexpr std::size_t max_clip_root_memberships = 4 * 1024 * 1024;

struct Failure {
    Diagnostic diagnostic;
};

[[noreturn]] void reject(std::string code, std::string message)
{
    throw Failure{{std::move(code), std::move(message)}};
}

void require(bool condition, std::string_view message)
{
    if (!condition)
        reject("model.invalid_source", std::string(message));
}

void budget(bool condition, std::string_view message)
{
    if (!condition)
        reject("model.budget_exceeded", std::string(message));
}

std::string name(const char* value) { return value ? value : ""; }

std::string path_text(const fs::path& path)
{
    const auto value = path.generic_u8string();
    return {value.begin(), value.end()};
}

std::string hash(std::span<const std::byte> bytes) { return "sha256:" + sha256_hex(bytes); }

bool contained(const fs::path& boundary, const fs::path& file)
{
    const auto relative = file.lexically_relative(boundary);
    return !relative.empty() && !relative.is_absolute() && *relative.begin() != "..";
}

std::vector<std::byte> read_file(const fs::path& path, const fs::path& boundary,
                                 std::size_t& remaining)
{
    require(fs::is_regular_file(path) && contained(boundary, fs::canonical(path)),
            "Model dependency must be a regular file within the source boundary.");
    const auto relative = path.lexically_normal().lexically_relative(boundary);
    require(!relative.empty() && !relative.is_absolute() && *relative.begin() != "..",
            "Model dependency path escapes the source boundary.");
    auto current = boundary;
    for (const auto& segment : relative) {
        current /= segment;
        require(!fs::is_symlink(fs::symlink_status(current)),
                "Model source and dependency paths must not traverse symbolic links.");
    }
    const auto size = fs::file_size(path);
    budget(size <= remaining, "Model source payload exceeds 64 MiB.");
    const auto before = fs::last_write_time(path);
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    std::ifstream input(path, std::ios::binary);
    require(input &&
                input.read(reinterpret_cast<char*>(bytes.data()),
                           static_cast<std::streamsize>(bytes.size())) &&
                input.peek() == std::char_traits<char>::eof() &&
                fs::last_write_time(path) == before,
            "Model source or dependency could not be read consistently.");
    remaining -= bytes.size();
    return bytes;
}

int hex(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

std::string local_uri(std::string_view uri)
{
    std::string decoded;
    for (std::size_t i = 0; i < uri.size(); ++i) {
        if (uri[i] == '%') {
            require(i + 2 < uri.size() && hex(uri[i + 1]) >= 0 && hex(uri[i + 2]) >= 0,
                    "Invalid percent-encoded model dependency URI.");
            decoded.push_back(static_cast<char>(hex(uri[i + 1]) * 16 + hex(uri[i + 2])));
            i += 2;
        } else {
            decoded.push_back(uri[i]);
        }
    }
    require(!decoded.empty() && valid_utf8(decoded) &&
                decoded.find_first_of("\\:?#") == std::string::npos &&
                std::none_of(decoded.begin(), decoded.end(),
                             [](unsigned char c) { return c < 32 || c == 127; }),
            "Remote or non-portable model dependency URI.");
    for (std::size_t start = 0; start <= decoded.size();) {
        const auto end = decoded.find('/', start);
        const auto part = std::string_view(decoded).substr(start, end - start);
        require(!part.empty() && part != "." && part != "..",
                "Model dependency URI contains path traversal or an absolute path.");
        if (end == std::string::npos)
            break;
        start = end + 1;
    }
    return decoded;
}

std::vector<std::byte> data_uri(std::string_view uri, std::size_t limit)
{
    constexpr std::string_view alphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const auto comma = uri.find(',');
    require(comma != std::string_view::npos && uri.substr(0, comma).ends_with(";base64"),
            "Only base64 data URIs are supported in models.");
    const auto encoded = uri.substr(comma + 1);
    require(encoded.size() % 4 == 0, "Malformed base64 model data URI.");
    const auto padding = encoded.ends_with("==") ? 2u : encoded.ends_with("=") ? 1u : 0u;
    const auto size = encoded.size() / 4 * 3 - padding;
    budget(size <= limit, "Decoded model data URI exceeds its byte budget.");
    std::vector<std::byte> result;
    result.reserve(size);
    for (std::size_t i = 0; i < encoded.size(); i += 4) {
        unsigned bits = 0;
        for (std::size_t j = 0; j < 4; ++j) {
            const auto c = encoded[i + j];
            const auto index = alphabet.find(c);
            const bool padded = i + j >= encoded.size() - padding;
            require(padded ? c == '=' : index != std::string_view::npos,
                    "Malformed base64 model data URI.");
            bits = (bits << 6) | (padded ? 0u : static_cast<unsigned>(index));
        }
        for (unsigned shift : {16u, 8u, 0u})
            if (result.size() < size)
                result.push_back(static_cast<std::byte>((bits >> shift) & 0xffu));
    }
    return result;
}

struct ParseMemory {
    std::size_t used = 0;
    struct alignas(std::max_align_t) Header {
        std::size_t size;
    };
    static void* allocate(void* user, cgltf_size size)
    {
        auto& self = *static_cast<ParseMemory*>(user);
        constexpr std::size_t limit = 256 * 1024 * 1024;
        if (size > limit - self.used || size > limit - sizeof(Header))
            return nullptr;
        auto* header = static_cast<Header*>(std::malloc(sizeof(Header) + size));
        if (!header)
            return nullptr;
        header->size = size;
        self.used += size;
        return header + 1;
    }
    static void release(void* user, void* pointer)
    {
        if (!pointer)
            return;
        auto& self = *static_cast<ParseMemory*>(user);
        auto* header = static_cast<Header*>(pointer) - 1;
        self.used -= header->size;
        std::free(header);
    }
};

struct SourceReader {
    fs::path directory;
    fs::path boundary;
    bool glb;
    std::size_t remaining;
    std::map<std::string, ModelSourceDependency> dependencies;

    ModelSourceDependency& dependency(std::string_view uri)
    {
        require(!glb, "External URIs are forbidden inside GLB sources.");
        auto relative = local_uri(uri);
        if (const auto found = dependencies.find(relative); found != dependencies.end())
            return found->second;
        const auto path = directory / fs::path(std::u8string(relative.begin(), relative.end()));
        auto bytes = read_file(path, boundary, remaining);
        auto digest = hash(bytes);
        return dependencies
            .emplace(relative,
                     ModelSourceDependency{relative, std::move(digest), std::move(bytes), {}})
            .first->second;
    }
};

std::uint32_t index_of(const auto* base, const auto* pointer)
{
    return static_cast<std::uint32_t>(pointer - base);
}

template<class Range> bool finite(const Range& values)
{
    return std::all_of(std::begin(values), std::end(values),
                       [](float value) { return std::isfinite(value); });
}

std::span<const std::byte> view_bytes(const cgltf_buffer_view& view)
{
    return {static_cast<const std::byte*>(view.buffer->data) + view.offset, view.size};
}

bool range_fits(std::size_t size, std::size_t offset, std::size_t count, std::size_t stride,
                std::size_t element)
{
    return offset <= size && count > 0 && stride >= element && element > 0 &&
           element <= size - offset && count - 1 <= (size - offset - element) / stride;
}

bool aligned(const cgltf_buffer_view& view, std::size_t offset, std::size_t component)
{
    return component && view.offset % component == 0 && offset % component == 0;
}

std::uint32_t unsigned_at(std::span<const std::byte> bytes, std::size_t offset,
                          std::size_t component)
{
    std::uint32_t result = 0;
    for (std::size_t i = 0; i < component; ++i)
        result |= std::to_integer<std::uint32_t>(bytes[offset + i]) << (8 * i);
    return result;
}

void validate_accessors(const cgltf_data& data)
{
    std::size_t remaining_sparse_index_bytes = model_limits::source_bytes;
    for (std::size_t i = 0; i < data.buffer_views_count; ++i) {
        const auto& view = data.buffer_views[i];
        require(!view.has_meshopt_compression, "EXT_meshopt_compression is unsupported.");
        require(view.buffer && view.buffer->data && view.offset <= view.buffer->size &&
                    view.size <= view.buffer->size - view.offset,
                "Model buffer view exceeds its buffer.");
    }
    for (std::size_t i = 0; i < data.accessors_count; ++i) {
        const auto& accessor = data.accessors[i];
        const auto component = cgltf_component_size(accessor.component_type);
        const auto element = cgltf_calc_size(accessor.type, accessor.component_type);
        require(component && element && accessor.count, "Invalid model accessor type or count.");
        if (accessor.buffer_view) {
            require(aligned(*accessor.buffer_view, accessor.offset, component) &&
                        accessor.stride % component == 0 &&
                        range_fits(accessor.buffer_view->size, accessor.offset, accessor.count,
                                   accessor.stride, element),
                    "Model accessor exceeds its buffer view or is misaligned.");
        } else {
            require(accessor.offset == 0, "Accessor without a buffer view has a byte offset.");
        }
        if (accessor.is_sparse) {
            const auto& sparse = accessor.sparse;
            const auto index_size = cgltf_component_size(sparse.indices_component_type);
            require(
                sparse.indices_buffer_view && sparse.values_buffer_view &&
                    (sparse.indices_component_type == cgltf_component_type_r_8u ||
                     sparse.indices_component_type == cgltf_component_type_r_16u ||
                     sparse.indices_component_type == cgltf_component_type_r_32u) &&
                    sparse.count <= accessor.count &&
                    aligned(*sparse.indices_buffer_view, sparse.indices_byte_offset, index_size) &&
                    aligned(*sparse.values_buffer_view, sparse.values_byte_offset, component) &&
                    range_fits(sparse.indices_buffer_view->size, sparse.indices_byte_offset,
                               sparse.count, index_size, index_size) &&
                    range_fits(sparse.values_buffer_view->size, sparse.values_byte_offset,
                               sparse.count, element, element),
                "Invalid sparse model accessor range.");
            const auto indices = view_bytes(*sparse.indices_buffer_view);
            budget(sparse.count <= remaining_sparse_index_bytes / index_size,
                   "Aggregate sparse index validation exceeds 64 MiB.");
            remaining_sparse_index_bytes -= sparse.count * index_size;
            std::uint32_t previous = 0;
            for (std::size_t j = 0; j < sparse.count; ++j) {
                const auto index =
                    unsigned_at(indices, sparse.indices_byte_offset + j * index_size, index_size);
                require(index < accessor.count && (j == 0 || index > previous),
                        "Sparse model accessor indices must be increasing and in range.");
                previous = index;
            }
        }
    }
}

std::vector<float> floats(const cgltf_accessor& accessor, std::size_t components)
{
    require(cgltf_num_components(accessor.type) == components,
            "Model accessor has an unexpected component count.");
    auto base = accessor;
    base.is_sparse = false;
    std::vector<float> result(accessor.count * components);
    require(cgltf_accessor_unpack_floats(&base, result.data(), result.size()) == result.size(),
            "Cannot unpack model accessor.");
    if (accessor.is_sparse) {
        const auto& sparse = accessor.sparse;
        auto values = base;
        values.count = sparse.count;
        values.buffer_view = sparse.values_buffer_view;
        values.offset = sparse.values_byte_offset;
        values.stride = cgltf_calc_size(accessor.type, accessor.component_type);
        std::vector<float> replacements(sparse.count * components);
        require(cgltf_accessor_unpack_floats(&values, replacements.data(), replacements.size()) ==
                    replacements.size(),
                "Cannot unpack sparse model accessor.");
        const auto indices = view_bytes(*sparse.indices_buffer_view);
        const auto index_size = cgltf_component_size(sparse.indices_component_type);
        for (std::size_t i = 0; i < sparse.count; ++i) {
            const auto index =
                unsigned_at(indices, sparse.indices_byte_offset + i * index_size, index_size);
            std::copy_n(replacements.data() + i * components, components,
                        result.data() + index * components);
        }
    }
    require(finite(result), "Non-finite model accessor values.");
    return result;
}

std::vector<std::uint32_t> unpack_indices(const cgltf_accessor* accessor, std::size_t count)
{
    std::vector<std::uint32_t> result(count);
    if (!accessor) {
        for (std::uint32_t i = 0; i < count; ++i)
            result[i] = i;
        return result;
    }
    const auto component = cgltf_component_size(accessor->component_type);
    require(accessor->type == cgltf_type_scalar &&
                (accessor->component_type == cgltf_component_type_r_8u ||
                 accessor->component_type == cgltf_component_type_r_16u ||
                 accessor->component_type == cgltf_component_type_r_32u) &&
                !accessor->normalized && accessor->stride == component,
            "Invalid model index accessor.");
    if (accessor->buffer_view) {
        const auto bytes = view_bytes(*accessor->buffer_view);
        for (std::size_t i = 0; i < count; ++i)
            result[i] = unsigned_at(bytes, accessor->offset + i * component, component);
    }
    if (accessor->is_sparse) {
        const auto& sparse = accessor->sparse;
        const auto indices = view_bytes(*sparse.indices_buffer_view);
        const auto values = view_bytes(*sparse.values_buffer_view);
        const auto index_size = cgltf_component_size(sparse.indices_component_type);
        for (std::size_t i = 0; i < sparse.count; ++i) {
            const auto index =
                unsigned_at(indices, sparse.indices_byte_offset + i * index_size, index_size);
            result[index] =
                unsigned_at(values, sparse.values_byte_offset + i * component, component);
        }
    }
    return result;
}

void warn(ModelPreparation& prepared, std::string code, std::string message)
{
    // Repeated attributes/materials need not produce one identical warning
    // each. Bound the number of distinct warnings in the inspection response.
    if (prepared.diagnostics.size() >= 256 ||
        std::any_of(prepared.diagnostics.begin(), prepared.diagnostics.end(),
                    [&](const auto& item) { return item.code == code && item.message == message; }))
        return;
    prepared.diagnostics.push_back({std::move(code), std::move(message), ErrorSeverity::Warning});
}

using Direction = std::array<double, 3>;

Direction difference(const std::array<float, 3>& a, const std::array<float, 3>& b)
{
    return {double(a[0]) - b[0], double(a[1]) - b[1], double(a[2]) - b[2]};
}

Direction cross_direction(const Direction& a, const Direction& b)
{
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

double dot_direction(const Direction& a, const Direction& b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

Direction unit_direction(Direction value, Direction fallback)
{
    const auto length = std::hypot(value[0], value[1], value[2]);
    if (!(length > 0) || !std::isfinite(length))
        return fallback;
    for (auto& component : value)
        component /= length;
    return value;
}

Direction vertex_normal(const PreparedModelVertex& vertex)
{
    return unit_direction({vertex.normal[0], vertex.normal[1], vertex.normal[2]}, {0, 0, 1});
}

Direction tangent_direction(const Direction& normal, Direction tangent)
{
    Direction axis{};
    const auto least = std::min_element(
        normal.begin(), normal.end(), [](double a, double b) { return std::abs(a) < std::abs(b); });
    axis[static_cast<std::size_t>(least - normal.begin())] = 1;
    const auto project = [&](Direction value) {
        const auto along = dot_direction(normal, value);
        for (std::size_t i = 0; i < 3; ++i)
            value[i] -= along * normal[i];
        return value;
    };
    return unit_direction(project(tangent), unit_direction(project(axis), {1, 0, 0}));
}

// Preserve source vertex indices for their first corner, duplicating only incompatible frames.
template<class Key, class Assign>
void split_model_corners(PreparedModelPrimitive& primitive, std::span<const Key> corner_keys,
                         std::size_t remaining_vertices,
                         std::vector<std::uint32_t>& source_vertices, Assign assign)
{
    std::vector<bool> visited(primitive.vertices.size());
    std::map<std::pair<std::uint32_t, Key>, std::uint32_t> remap;
    for (std::size_t corner = 0; corner < primitive.indices.size(); ++corner) {
        const auto source = primitive.indices[corner];
        const auto& key = corner_keys[corner];
        auto [found, inserted] = remap.try_emplace({source, key}, source);
        if (inserted) {
            if (visited[source]) {
                budget(primitive.vertices.size() < model_limits::primitive_vertices &&
                           primitive.vertices.size() < remaining_vertices,
                       "Model vertex budget exceeded after normal/tangent seam splitting.");
                found->second = static_cast<std::uint32_t>(primitive.vertices.size());
                const auto copy = primitive.vertices[source];
                primitive.vertices.push_back(copy);
                source_vertices.push_back(source_vertices[source]);
            }
            visited[source] = true;
            assign(primitive.vertices[found->second], key);
        }
        primitive.indices[corner] = found->second;
    }
}

void synthesize_normals(PreparedModelPrimitive& primitive, std::size_t remaining_vertices,
                        std::vector<std::uint32_t>& source_vertices)
{
    using Normal = std::array<float, 3>;
    std::vector<Normal> corner_normals(primitive.indices.size());
    for (std::size_t i = 0; i < primitive.indices.size(); i += 3) {
        const auto& a = primitive.vertices[primitive.indices[i]].position;
        const auto& b = primitive.vertices[primitive.indices[i + 1]].position;
        const auto& c = primitive.vertices[primitive.indices[i + 2]].position;
        const auto n =
            unit_direction(cross_direction(difference(b, a), difference(c, a)), {0, 0, 1});
        const Normal normal{float(n[0]), float(n[1]), float(n[2])};
        std::fill_n(corner_normals.begin() + i, 3, normal);
    }
    for (auto& vertex : primitive.vertices)
        vertex.normal = {0, 0, 1};
    split_model_corners(primitive, std::span<const Normal>(corner_normals), remaining_vertices,
                        source_vertices,
                        [](auto& vertex, const auto& normal) { vertex.normal = normal; });
}

void synthesize_tangents(PreparedModelPrimitive& primitive, bool has_uv,
                         std::size_t remaining_vertices,
                         std::vector<std::uint32_t>& source_vertices)
{
    std::vector<int> signs(primitive.indices.size(), 1);
    std::vector<Direction> directions(primitive.indices.size());
    for (std::size_t i = 0; i < primitive.indices.size(); i += 3) {
        const auto& a = primitive.vertices[primitive.indices[i]];
        const auto& b = primitive.vertices[primitive.indices[i + 1]];
        const auto& c = primitive.vertices[primitive.indices[i + 2]];
        const auto ab = difference(b.position, a.position);
        const auto ac = difference(c.position, a.position);
        const double s1 = double(b.uv[0]) - a.uv[0], t1 = double(b.uv[1]) - a.uv[1];
        const double s2 = double(c.uv[0]) - a.uv[0], t2 = double(c.uv[1]) - a.uv[1];
        const auto determinant = s1 * t2 - s2 * t1;
        Direction tangent{}, bitangent{};
        if (has_uv && determinant != 0) {
            for (std::size_t axis = 0; axis < 3; ++axis) {
                tangent[axis] = (t2 * ab[axis] - t1 * ac[axis]) / determinant;
                bitangent[axis] = (s1 * ac[axis] - s2 * ab[axis]) / determinant;
            }
        }
        for (std::size_t corner = i; corner < i + 3; ++corner) {
            const auto normal = vertex_normal(primitive.vertices[primitive.indices[corner]]);
            const auto direction = tangent_direction(normal, tangent);
            directions[corner] = direction;
            signs[corner] =
                dot_direction(cross_direction(normal, direction), bitangent) < 0 ? -1 : 1;
        }
    }
    split_model_corners(primitive, std::span<const int>(signs), remaining_vertices, source_vertices,
                        [](auto& vertex, int sign) { vertex.tangent[3] = float(sign); });
    std::vector<Direction> sums(primitive.vertices.size());
    for (std::size_t corner = 0; corner < primitive.indices.size(); ++corner)
        for (std::size_t axis = 0; axis < 3; ++axis)
            sums[primitive.indices[corner]][axis] += directions[corner][axis];
    for (std::size_t i = 0; i < primitive.vertices.size(); ++i) {
        auto& vertex = primitive.vertices[i];
        const auto direction = tangent_direction(vertex_normal(vertex), sums[i]);
        for (std::size_t axis = 0; axis < direction.size(); ++axis)
            vertex.tangent[axis] = static_cast<float>(direction[axis]);
    }
}

void prepare_influences(PreparedModelPrimitive& primitive,
                        const std::array<const cgltf_accessor*, 2>& joints,
                        const std::array<const cgltf_accessor*, 2>& weights,
                        std::size_t joint_limit, ModelPreparation& output)
{
    const auto count = primitive.vertices.size();
    require(bool(joints[0]) == bool(weights[0]) && bool(joints[1]) == bool(weights[1]) &&
                (!joints[1] || joints[0]),
            "Model joint and weight attribute sets must be paired.");
    if (!joints[0])
        return;
    primitive.has_skin_weights = true;
    for (std::size_t set = 0; set < joints.size() && joints[set]; ++set) {
        const auto& j = *joints[set];
        const auto& w = *weights[set];
        require(j.count == count && w.count == count && !j.normalized &&
                    (j.component_type == cgltf_component_type_r_8u ||
                     j.component_type == cgltf_component_type_r_16u) &&
                    ((w.component_type == cgltf_component_type_r_32f && !w.normalized) ||
                     ((w.component_type == cgltf_component_type_r_8u ||
                       w.component_type == cgltf_component_type_r_16u) &&
                      w.normalized)),
                "Invalid Model joint or weight accessor.");
        const auto indices = floats(j, 4);
        const auto values = floats(w, 4);
        for (std::size_t i = 0; i < count; ++i) {
            auto& vertex = primitive.vertices[i];
            float sum = 0;
            for (std::size_t k = 0; k < 4; ++k) {
                const auto weight = values[i * 4 + k];
                const auto index = indices[i * 4 + k];
                require(weight >= 0 && weight <= 1 && index >= 0 && index < joint_limit &&
                            index <= 255 && std::floor(index) == index,
                        "Model joint index or weight is out of range.");
                if (set == 1) {
                    if (weight > 1e-4f)
                        reject("model.skin_secondary_weights",
                               "Secondary skin influence exceeds 1e-4.");
                    if (weight > 0)
                        warn(output, "model.skin_weights_pruned",
                             "Negligible secondary skin influences were pruned and normalized.");
                } else {
                    vertex.joints[k] = static_cast<std::uint8_t>(index);
                    vertex.weights[k] = weight;
                    sum += weight;
                }
            }
            if (set == 0) {
                require(sum > 0, "Model vertex has no positive primary skin influence.");
                for (auto& weight : vertex.weights)
                    weight /= sum;
            }
        }
    }
}

void prepare_morph_deltas(const cgltf_primitive& source, PreparedModelPrimitive& primitive,
                          std::span<const std::uint32_t> source_vertices, std::size_t source_count,
                          std::size_t& remaining)
{
    for (std::size_t t = 0; t < source.targets_count; ++t) {
        const auto& target = source.targets[t];
        std::array<std::vector<float>, 3> values;
        for (std::size_t a = 0; a < target.attributes_count; ++a) {
            const auto& attribute = target.attributes[a];
            const auto slot = attribute.type == cgltf_attribute_type_position  ? 0u
                              : attribute.type == cgltf_attribute_type_normal  ? 1u
                              : attribute.type == cgltf_attribute_type_tangent ? 2u
                                                                               : 3u;
            require(slot < values.size() && values[slot].empty() && attribute.data &&
                        attribute.data->count == source_count &&
                        attribute.data->component_type == cgltf_component_type_r_32f &&
                        !attribute.data->normalized,
                    "Invalid Model morph target attribute.");
            values[slot] = floats(*attribute.data, 3);
        }
        auto& deltas = primitive.morph_deltas.emplace_back();
        for (std::size_t i = 0; i < source_vertices.size(); ++i) {
            const auto read = [&](std::size_t slot) -> std::optional<std::array<float, 3>> {
                if (values[slot].empty())
                    return {};
                std::array<float, 3> delta{};
                std::copy_n(values[slot].data() + 3 * source_vertices[i], 3, delta.begin());
                if (std::ranges::none_of(delta, [](float component) {
                        return std::abs(component) > model_limits::morph_delta_epsilon;
                    }))
                    return {};
                return delta;
            };
            const auto position = read(0), normal = read(1), tangent = read(2);
            if (!position && !normal && !tangent)
                continue;
            budget(remaining > 0, "Model sparse morph delta budget exceeded.");
            --remaining;
            deltas.push_back({static_cast<std::uint32_t>(i),
                              position.value_or(std::array<float, 3>{}), normal, tangent});
        }
    }
}

void prepare_geometry(const cgltf_data& data, ModelPreparation& output)
{
    std::size_t total_vertices = 0, total_indices = 0;
    std::size_t remaining_deltas = model_limits::sparse_morph_deltas;
    // Validate both primary and discarded secondary indices against every
    // skin using a shared mesh, before pruning secondary influences.
    std::map<const cgltf_mesh*, std::size_t> joint_limits;
    for (std::size_t n = 0; n < data.nodes_count; ++n) {
        const auto& node = data.nodes[n];
        if (!node.mesh || !node.skin)
            continue;
        const auto [it, inserted] = joint_limits.try_emplace(
            node.mesh, std::min<std::size_t>(node.skin->joints_count, model_limits::skin_joints));
        if (!inserted)
            it->second = std::min(it->second, node.skin->joints_count);
    }
    for (std::size_t m = 0; m < data.meshes_count; ++m) {
        const auto& mesh = data.meshes[m];
        require(mesh.primitives_count, "Invalid empty mesh.");
        PreparedModelMesh prepared_mesh;
        const auto target_count = mesh.primitives[0].targets_count;
        budget(target_count <= model_limits::morph_targets, "Model morph target budget exceeded.");
        require((!mesh.weights_count || mesh.weights_count == target_count) &&
                    (!mesh.target_names_count || mesh.target_names_count == target_count),
                "Model morph target metadata count mismatch.");
        for (std::size_t t = 0; t < target_count; ++t) {
            const auto weight = mesh.weights_count ? mesh.weights[t] : 0.f;
            require(std::isfinite(weight), "Non-finite default morph weight.");
            prepared_mesh.morph_targets.push_back(
                {mesh.target_names_count ? name(mesh.target_names[t]) : "", weight});
        }
        for (std::size_t p = 0; p < mesh.primitives_count; ++p) {
            const auto& primitive = mesh.primitives[p];
            require(!primitive.has_draco_mesh_compression &&
                        primitive.targets_count == target_count,
                    "Draco compression or inconsistent mesh morph targets.");
            require(primitive.type == cgltf_primitive_type_triangles ||
                        primitive.type == cgltf_primitive_type_triangle_strip ||
                        primitive.type == cgltf_primitive_type_triangle_fan,
                    "Only triangle mesh primitives are supported.");
            const cgltf_accessor* positions = nullptr;
            const cgltf_accessor* normals = nullptr;
            const cgltf_accessor* tangents = nullptr;
            const cgltf_accessor* uvs = nullptr;
            const cgltf_accessor* colors = nullptr;
            std::array<const cgltf_accessor*, 2> joints{}, weights{};
            for (std::size_t a = 0; a < primitive.attributes_count; ++a) {
                const auto& attribute = primitive.attributes[a];
                require(attribute.data, "Missing model vertex accessor.");
                const cgltf_accessor** destination = nullptr;
                switch (attribute.type) {
                case cgltf_attribute_type_position:
                    destination = &positions;
                    break;
                case cgltf_attribute_type_normal:
                    destination = &normals;
                    break;
                case cgltf_attribute_type_tangent:
                    destination = &tangents;
                    break;
                case cgltf_attribute_type_texcoord:
                    if (attribute.index == 0)
                        destination = &uvs;
                    break;
                case cgltf_attribute_type_color:
                    if (attribute.index == 0)
                        destination = &colors;
                    break;
                case cgltf_attribute_type_joints:
                case cgltf_attribute_type_weights:
                    require(attribute.index >= 0 && attribute.index < 2,
                            "Model supports only two source skin influence sets.");
                    destination = attribute.type == cgltf_attribute_type_joints
                                      ? &joints[attribute.index]
                                      : &weights[attribute.index];
                    break;
                default:
                    break;
                }
                if (destination) {
                    require(!*destination, "Duplicate model vertex attribute.");
                    *destination = attribute.data;
                } else {
                    warn(output, "model.ignored_attribute", "Unused vertex attribute ignored.");
                }
            }
            require(positions && positions->type == cgltf_type_vec3 &&
                        positions->component_type == cgltf_component_type_r_32f,
                    "Model POSITION must be a float VEC3 accessor.");
            const auto count = positions->count;
            budget(count <= model_limits::primitive_vertices &&
                       count <= model_limits::vertices - total_vertices,
                   "Model vertex budget exceeded.");
            const auto input_count = primitive.indices ? primitive.indices->count : count;
            require(input_count >= 3, "Triangle primitive has fewer than three indices.");
            const bool triangles = primitive.type == cgltf_primitive_type_triangles;
            require(!triangles || input_count % 3 == 0,
                    "Triangle index count is not divisible by 3.");
            budget(triangles ? input_count <= model_limits::indices - total_indices
                             : input_count - 2 <= (model_limits::indices - total_indices) / 3,
                   "Model index budget exceeded.");
            const auto indices = unpack_indices(primitive.indices, input_count);
            require(std::all_of(indices.begin(), indices.end(),
                                [&](auto index) { return index < count; }),
                    "Model index exceeds vertex count.");
            PreparedModelPrimitive prepared;
            if (primitive.material)
                prepared.material = index_of(data.materials, primitive.material);
            prepared.vertices.resize(count);
            const auto apply = [&](const cgltf_accessor* accessor, std::size_t components,
                                   auto member) {
                if (!accessor)
                    return;
                require(accessor->count == count, "Mismatched vertex attribute counts.");
                const auto values = floats(*accessor, components);
                for (std::size_t i = 0; i < count; ++i)
                    std::copy_n(values.data() + i * components, components,
                                (prepared.vertices[i].*member).begin());
            };
            apply(positions, 3, &PreparedModelVertex::position);
            apply(normals, 3, &PreparedModelVertex::normal);
            apply(tangents, 4, &PreparedModelVertex::tangent);
            apply(uvs, 2, &PreparedModelVertex::uv);
            if (colors) {
                const auto components = cgltf_num_components(colors->type);
                require(components == 3 || components == 4, "COLOR_0 must be VEC3 or VEC4.");
                apply(colors, components, &PreparedModelVertex::color);
            }
            const auto limit = joint_limits.find(&mesh);
            prepare_influences(
                prepared, joints, weights,
                limit == joint_limits.end() ? model_limits::skin_joints : limit->second, output);
            if (triangles) {
                prepared.indices = indices;
            } else {
                prepared.indices.reserve((input_count - 2) * 3);
                for (std::size_t i = 2; i < input_count; ++i) {
                    if (primitive.type == cgltf_primitive_type_triangle_fan)
                        prepared.indices.insert(prepared.indices.end(),
                                                {indices[0], indices[i - 1], indices[i]});
                    else if (i % 2 == 0)
                        prepared.indices.insert(prepared.indices.end(),
                                                {indices[i - 2], indices[i - 1], indices[i]});
                    else
                        prepared.indices.insert(prepared.indices.end(),
                                                {indices[i - 1], indices[i - 2], indices[i]});
                }
            }
            const auto remaining_vertices = model_limits::vertices - total_vertices;
            std::vector<std::uint32_t> source_vertices(count);
            for (std::uint32_t i = 0; i < count; ++i)
                source_vertices[i] = i;
            if (!normals)
                synthesize_normals(prepared, remaining_vertices, source_vertices);
            if (!tangents)
                synthesize_tangents(prepared, uvs != nullptr, remaining_vertices, source_vertices);
            prepare_morph_deltas(primitive, prepared, source_vertices, count, remaining_deltas);
            for (std::size_t t = 0; t < target_count; ++t) {
                auto& bounds = prepared_mesh.morph_targets[t].position_deltas;
                for (const auto& delta : prepared.morph_deltas[t]) {
                    if (delta.position == std::array<float, 3>{})
                        continue;
                    if (!bounds)
                        bounds.emplace();
                    for (std::size_t axis = 0; axis < 3; ++axis) {
                        bounds->min[axis] = std::min(bounds->min[axis], delta.position[axis]);
                        bounds->max[axis] = std::max(bounds->max[axis], delta.position[axis]);
                    }
                }
            }
            total_vertices += prepared.vertices.size();
            total_indices += prepared.indices.size();
            prepared_mesh.primitives.push_back(std::move(prepared));
        }
        auto& names = output.binding_source.morph_targets.emplace_back();
        for (const auto& target : prepared_mesh.morph_targets)
            names.push_back(target.name);
        output.model.meshes.push_back(std::move(prepared_mesh));
    }
}

ModelWrap wrap(cgltf_wrap_mode mode)
{
    switch (mode) {
    case cgltf_wrap_mode_repeat:
        return ModelWrap::Repeat;
    case cgltf_wrap_mode_clamp_to_edge:
        return ModelWrap::ClampToEdge;
    case cgltf_wrap_mode_mirrored_repeat:
        return ModelWrap::MirroredRepeat;
    }
    reject("model.invalid_sampler", "Invalid glTF sampler wrap mode.");
}

void set_sampler(PreparedModelTextureSlot& slot, const cgltf_sampler& sampler)
{
    slot.wrap_u = wrap(sampler.wrap_s);
    slot.wrap_v = wrap(sampler.wrap_t);
    switch (sampler.mag_filter) {
    case cgltf_filter_type_nearest:
        slot.mag_filter = ModelFilter::Nearest;
        break;
    case cgltf_filter_type_undefined:
    case cgltf_filter_type_linear:
        slot.mag_filter = ModelFilter::Linear;
        break;
    default:
        reject("model.invalid_sampler", "Invalid glTF magnification filter.");
    }
    switch (sampler.min_filter) {
    case cgltf_filter_type_nearest:
        slot.min_filter = ModelFilter::Nearest;
        slot.mip_filter = ModelMipFilter::None;
        break;
    case cgltf_filter_type_linear:
        slot.mip_filter = ModelMipFilter::None;
        break;
    case cgltf_filter_type_nearest_mipmap_nearest:
        slot.min_filter = ModelFilter::Nearest;
        slot.mip_filter = ModelMipFilter::Nearest;
        break;
    case cgltf_filter_type_linear_mipmap_nearest:
        slot.mip_filter = ModelMipFilter::Nearest;
        break;
    case cgltf_filter_type_nearest_mipmap_linear:
        slot.min_filter = ModelFilter::Nearest;
        break;
    case cgltf_filter_type_undefined:
    case cgltf_filter_type_linear_mipmap_linear:
        break;
    default:
        reject("model.invalid_sampler", "Invalid glTF minification filter.");
    }
}

std::pair<std::string, ModelImageInfo> image_format(std::span<const std::byte> bytes,
                                                    std::size_t& raster_budget)
{
    const std::string mime =
        !bytes.empty() && bytes.front() == std::byte{137} ? "image/png" : "image/jpeg";
    const auto info = inspect_model_image_header(bytes, mime);
    require(info.has_value(), "Invalid PNG or JPEG Model image structure or dimensions.");
    const auto pixels = std::uint64_t{info->width} * info->height;
    budget(pixels <= raster_budget / 4, "Decoded Model image budget exceeds 256 MiB.");
    raster_budget -= static_cast<std::size_t>(pixels) * 4;
    if (mime == "image/png") {
        // libpng decodes into an explicitly sized output buffer. Do not hand
        // compressed PNG data to a decoder that grows its inflater output
        // without reference to the admitted raster dimensions.
        png_image image{};
        image.version = PNG_IMAGE_VERSION;
        struct Release {
            png_image& image;
            ~Release() { png_image_free(&image); }
        } release{image};
        require(png_image_begin_read_from_memory(&image, bytes.data(), bytes.size()) != 0 &&
                    image.width == info->width && image.height == info->height,
                "Model PNG header cannot be decoded.");
        image.format = PNG_FORMAT_RGBA;
        std::vector<std::byte> rgba(static_cast<std::size_t>(pixels) * 4);
        require(png_image_finish_read(&image, nullptr, rgba.data(), 0, nullptr) != 0,
                "Model PNG cannot be decoded as a single RGBA8 raster.");
        return {mime, *info};
    }
    bx::DefaultAllocator allocator;
    std::unique_ptr<bimg::ImageContainer, decltype(&bimg::imageFree)> decoded(
        bimg::imageParse(&allocator, bytes.data(), static_cast<std::uint32_t>(bytes.size()),
                         bimg::TextureFormat::RGBA8),
        bimg::imageFree);
    require(decoded && decoded->m_width == info->width && decoded->m_height == info->height &&
                decoded->m_numLayers == 1 && bimg::imageGetNumSlices(*decoded) == 1,
            "Model image cannot be decoded as a single RGBA8 raster.");
    return {mime, *info};
}

void prepare_images(const cgltf_data& data, SourceReader& reader, ModelPreparation& output)
{
    std::size_t image_budget = model_limits::source_bytes;
    std::size_t raster_budget = model_decoded_image_bytes;
    for (std::uint32_t i = 0; i < data.images_count; ++i) {
        const auto& image = data.images[i];
        ModelImageMetadata metadata;
        metadata.name = name(image.name);
        std::vector<std::byte> bytes;
        require(bool(image.uri) != bool(image.buffer_view), "Model image must have one source.");
        if (image.uri) {
            const std::string_view uri(image.uri);
            if (uri.starts_with("data:")) {
                require(uri.starts_with("data:image/png;base64,") ||
                            uri.starts_with("data:image/jpeg;base64,"),
                        "Model image data URI must identify PNG or JPEG.");
                bytes = data_uri(uri, image_budget);
            } else {
                auto& dependency = reader.dependency(uri);
                budget(dependency.bytes.size() <= image_budget,
                       "Model image byte budget exceeded.");
                metadata.dependency = dependency.relative_path;
                dependency.images.push_back(i);
                bytes = dependency.bytes;
            }
        } else {
            const auto view = view_bytes(*image.buffer_view);
            budget(view.size() <= image_budget, "Model image byte budget exceeded.");
            bytes.assign(view.begin(), view.end());
        }
        image_budget -= bytes.size();
        auto [mime, info] = image_format(bytes, raster_budget);
        require(!image.uri || !std::string_view(image.uri).starts_with("data:") ||
                    std::string_view(image.uri).starts_with("data:" + mime + ";base64,"),
                "Model image data URI MIME type mismatch.");
        // cgltf retains JSON escapes in strings, including the optional escaped
        // slash in a MIME type (used by Seed-san). Compare decoded text without
        // relaxing the actual format/signature check.
        if (image.mime_type) {
            std::string declared_mime(image.mime_type);
            declared_mime.resize(cgltf_decode_string(declared_mime.data()));
            require(mime == declared_mime, "Model image MIME type mismatch.");
        }
        metadata.has_alpha = info.has_alpha;
        output.model.images.push_back({std::move(mime), info.width, info.height});
        metadata.bytes = std::move(bytes);
        output.images.push_back(std::move(metadata));
    }
}

using Json = jsoncons::json;

const Json empty_object = Json::object();
const Json empty_array = Json::array();

const Json& object(const Json& value)
{
    require(value.is_object(), "VRM extension expected an object.");
    return value;
}

const Json& member(const Json& value, const char* key)
{
    const auto& obj = object(value);
    const auto* found = json_access::member(obj, key);
    require(found != nullptr, std::string("Missing VRM field: ") + key);
    return *found;
}

const Json& optional_object(const Json& value, const char* key)
{
    const auto& obj = object(value);
    const auto* found = json_access::member(obj, key);
    return !found ? empty_object : object(*found);
}

const Json& optional_array(const Json& value, const char* key)
{
    const auto& obj = object(value);
    const auto* found = json_access::member(obj, key);
    if (!found)
        return empty_array;
    require(found->is_array(), std::string("Expected VRM array: ") + key);
    return *found;
}

std::uint32_t json_index(const Json& value, std::size_t count)
{
    const auto index = json_access::get<std::uint32_t>(value);
    require(index && *index < count, "VRM index is outside the source catalogue.");
    return *index;
}

std::uint32_t json_index(const Json& value, const char* key, std::size_t count)
{
    return json_index(member(value, key), count);
}

std::string json_string(const Json& value, const char* key, std::string fallback = {})
{
    const auto& obj = object(value);
    const auto* found = json_access::member(obj, key);
    if (!found)
        return fallback;
    const auto text = json_access::get<std::string>(*found);
    require(text.has_value(), std::string("Expected VRM string: ") + key);
    return *text;
}

bool json_bool(const Json& value, const char* key, bool fallback = false)
{
    const auto& obj = object(value);
    const auto* found = json_access::member(obj, key);
    if (!found)
        return fallback;
    const auto boolean = json_access::get<bool>(*found);
    require(boolean.has_value(), std::string("Expected VRM boolean: ") + key);
    return *boolean;
}

float json_number(const Json& value)
{
    const auto result = json_access::get<float>(value);
    require(result.has_value(), "Expected a VRM number.");
    require(std::isfinite(*result), "Non-finite VRM number.");
    return *result;
}

float json_number(const Json& value, const char* key, float fallback)
{
    const auto& obj = object(value);
    const auto* found = json_access::member(obj, key);
    return !found ? fallback : json_number(*found);
}

template<std::size_t N> std::array<float, N> json_vector(const Json& value)
{
    require(value.is_array() && value.size() == N, "Invalid VRM vector width.");
    std::array<float, N> result{};
    for (std::size_t i = 0; i < N; ++i)
        result[i] = json_number(*json_access::element(value, i));
    return result;
}

Vec3 json_vec3(const Json& value, const char* key, Vec3 fallback = {})
{
    const auto& obj = object(value);
    const auto* found = json_access::member(obj, key);
    if (!found)
        return fallback;
    const auto v = json_vector<3>(*found);
    return {v[0], v[1], v[2]};
}

Vec2 json_vec2(const Json& value, const char* key, Vec2 fallback = {})
{
    const auto& obj = object(value);
    const auto* found = json_access::member(obj, key);
    if (!found)
        return fallback;
    const auto v = json_vector<2>(*found);
    return {v[0], v[1]};
}

template<class Enum, std::size_t N>
Enum json_enum(const Json& value, const char* key, const std::array<std::string_view, N>& names,
               Enum fallback)
{
    const auto& obj = object(value);
    const auto* found = json_access::member(obj, key);
    if (!found)
        return fallback;
    const auto text = json_access::get<std::string_view>(*found);
    require(text.has_value(), std::string("Expected VRM enum: ") + key);
    const auto entry = std::ranges::find(names, *text);
    require(entry != names.end(), std::string("Invalid VRM enum: ") + key);
    return static_cast<Enum>(entry - names.begin());
}

const cgltf_extension* find_extension(const cgltf_extension* extensions, std::size_t count,
                                      std::string_view key)
{
    for (std::size_t i = 0; i < count; ++i)
        if (extensions[i].name && key == extensions[i].name)
            return &extensions[i];
    return nullptr;
}

void require_version(const Json& value)
{
    if (json_string(value, "specVersion") != "1.0")
        reject("model.unsupported_vrm_version", "Only VRM extension specVersion 1.0 is supported.");
}

Json extension_json(const cgltf_extension& extension)
{
    require(extension.data != nullptr, "Missing VRM extension payload.");
    auto result = json_access::parse(extension.data);
    require(result && result->is_object(), "VRM extension expected an object.");
    require_version(*result);
    return std::move(*result);
}

const cgltf_extension* root_extension(const cgltf_data& data, std::string_view key)
{
    return find_extension(data.data_extensions, data.data_extensions_count, key);
}

PreparedModelTextureSlot mtoon_texture(const cgltf_data& data, const Json& value,
                                       std::size_t& slots)
{
    budget(++slots <= model_limits::texture_slots, "Model texture slot budget exceeded.");
    const auto& texture = data.textures[json_index(value, "index", data.textures_count)];
    require(texture.image, "MToon texture has no supported source image.");
    PreparedModelTextureSlot slot{};
    slot.image = index_of(data.images, texture.image);
    if (texture.sampler)
        set_sampler(slot, *texture.sampler);
    const Json* texcoord = json_access::member(value, "texCoord");
    const auto& extensions = optional_object(value, "extensions");
    if (extensions.contains("KHR_texture_transform")) {
        const auto& transform = object(member(extensions, "KHR_texture_transform"));
        if (transform.contains("texCoord"))
            texcoord = json_access::member(transform, "texCoord");
        const auto offset = json_vec2(transform, "offset");
        const auto scale = json_vec2(transform, "scale", {1, 1});
        slot.offset = {offset.x, offset.y};
        slot.scale = {scale.x, scale.y};
        slot.rotation = json_number(transform, "rotation", 0);
    }
    require(!texcoord || json_access::get<std::uint32_t>(*texcoord) == 0,
            "MToon textures require TEXCOORD_0.");
    return slot;
}

PreparedModelMToon prepare_mtoon(const cgltf_data& data, const Json& source, std::size_t& slots)
{
    PreparedModelMToon result;
    result.transparent_with_z_write = json_bool(source, "transparentWithZWrite");
    if (source.contains("renderQueueOffsetNumber")) {
        const auto offset = json_access::member_as<std::int32_t>(source, "renderQueueOffsetNumber");
        require(offset && *offset >= (result.transparent_with_z_write ? 0 : -9) &&
                    *offset <= (result.transparent_with_z_write ? 9 : 0),
                "MToon renderQueueOffsetNumber is outside the ZWrite range.");
        result.render_queue_offset = *offset;
    }
    result.shade_color = json_vec3(source, "shadeColorFactor", result.shade_color);
    result.shading_shift = json_number(source, "shadingShiftFactor", result.shading_shift);
    result.shading_toony = json_number(source, "shadingToonyFactor", result.shading_toony);
    result.gi_equalization = json_number(source, "giEqualizationFactor", result.gi_equalization);
    result.matcap_factor = json_vec3(source, "matcapFactor", result.matcap_factor);
    result.parametric_rim_color = json_vec3(source, "parametricRimColorFactor");
    result.rim_lighting_mix = json_number(source, "rimLightingMixFactor", result.rim_lighting_mix);
    result.parametric_rim_fresnel_power =
        json_number(source, "parametricRimFresnelPowerFactor", result.parametric_rim_fresnel_power);
    result.parametric_rim_lift = json_number(source, "parametricRimLiftFactor", 0);
    result.outline_mode =
        json_enum(source, "outlineWidthMode",
                  std::array<std::string_view, 3>{"none", "worldCoordinates", "screenCoordinates"},
                  ModelMToonOutlineMode::None);
    result.outline_width = json_number(source, "outlineWidthFactor", 0);
    result.outline_color = json_vec3(source, "outlineColorFactor");
    result.outline_lighting_mix = json_number(source, "outlineLightingMixFactor", 1);
    result.uv_animation_scroll_x = json_number(source, "uvAnimationScrollXSpeedFactor", 0);
    result.uv_animation_scroll_y = json_number(source, "uvAnimationScrollYSpeedFactor", 0);
    result.uv_animation_rotation = json_number(source, "uvAnimationRotationSpeedFactor", 0);
    constexpr std::array keys{
        "shadeMultiplyTexture", "shadingShiftTexture",         "matcapTexture",
        "rimMultiplyTexture",   "outlineWidthMultiplyTexture", "uvAnimationMaskTexture"};
    for (std::size_t i = 0; i < keys.size(); ++i)
        if (source.contains(keys[i]))
            result.*PreparedModelMToon::texture_members[i] =
                mtoon_texture(data, member(source, keys[i]), slots);
    if (source.contains("shadingShiftTexture"))
        result.shading_shift_texture_scale =
            json_number(member(source, "shadingShiftTexture"), "scale", 1);
    return result;
}

void prepare_materials(const cgltf_data& data, ModelPreparation& output)
{
    std::size_t slots = 0;
    for (std::size_t i = 0; i < data.materials_count; ++i) {
        const auto& material = data.materials[i];
        PreparedModelMaterial prepared;
        prepared.name = name(material.name);
        std::copy_n(material.pbr_metallic_roughness.base_color_factor, 4,
                    prepared.base_color.begin());
        require(material.alpha_mode < cgltf_alpha_mode_max_enum, "Invalid model alpha mode.");
        prepared.alpha_mode = static_cast<ModelAlphaMode>(material.alpha_mode);
        prepared.alpha_cutoff = material.alpha_cutoff;
        prepared.double_sided = material.double_sided != 0;
        prepared.unlit = material.unlit != 0;
        prepared.metallic_factor = material.pbr_metallic_roughness.metallic_factor;
        prepared.roughness_factor = material.pbr_metallic_roughness.roughness_factor;
        prepared.normal_scale = material.normal_texture.texture ? material.normal_texture.scale : 1;
        prepared.occlusion_strength =
            material.occlusion_texture.texture ? material.occlusion_texture.scale : 1;
        const auto emissive_strength =
            material.has_emissive_strength ? material.emissive_strength.emissive_strength : 1.0f;
        require(std::isfinite(emissive_strength) && emissive_strength >= 0,
                "Invalid glTF emissive strength.");
        for (std::size_t axis = 0; axis < prepared.emissive_factor.size(); ++axis)
            prepared.emissive_factor[axis] = material.emissive_factor[axis] * emissive_strength;
        const std::array<const cgltf_texture_view*, 5> textures{
            &material.pbr_metallic_roughness.base_color_texture,
            &material.pbr_metallic_roughness.metallic_roughness_texture, &material.normal_texture,
            &material.occlusion_texture, &material.emissive_texture};
        for (const auto channel : model_texture_channels) {
            const auto& texture = *textures[static_cast<std::size_t>(channel)];
            if (!texture.texture)
                continue;
            budget(++slots <= model_limits::texture_slots, "Model texture slot budget exceeded.");
            require(texture.texture->image, "Model texture has no supported source image.");
            const auto channel_name = std::string(model_texture_channel_name(channel));
            if ((texture.has_transform && texture.transform.has_texcoord
                     ? texture.transform.texcoord
                     : texture.texcoord) != 0)
                reject("model.texture_texcoord",
                       "Model " + channel_name + " texture requires TEXCOORD_0.");
            PreparedModelTextureSlot slot{};
            slot.image = index_of(data.images, texture.texture->image);
            if (texture.texture->sampler)
                set_sampler(slot, *texture.texture->sampler);
            if (texture.has_transform) {
                std::copy_n(texture.transform.offset, 2, slot.offset.begin());
                std::copy_n(texture.transform.scale, 2, slot.scale.begin());
                slot.rotation = texture.transform.rotation;
            }
            if (channel != ModelTextureChannel::BaseColor) {
                const auto primary =
                    prepared.base_color_texture.value_or(PreparedModelTextureSlot{});
                if (slot.offset != primary.offset || slot.scale != primary.scale ||
                    slot.rotation != primary.rotation)
                    warn(
                        output, "model.secondary_texture_transform",
                        "Model " + channel_name +
                            " UV transform differs from baseColor; the primary transform is used.");
            }
            prepared.texture(channel) = slot;
        }
        if (const auto* mtoon = find_extension(material.extensions, material.extensions_count,
                                               "VRMC_materials_mtoon")) {
            prepared.mtoon = prepare_mtoon(data, extension_json(*mtoon), slots);
            prepared.unlit = false;
        }
        output.binding_source.materials.push_back(prepared.name);
        output.model.materials.push_back(std::move(prepared));
    }
    // The implicit glTF material is a real, stable slot just like an explicitly authored one.
    std::optional<std::uint32_t> default_material;
    for (auto& mesh : output.model.meshes) {
        for (auto& primitive : mesh.primitives) {
            if (primitive.material)
                continue;
            if (!default_material) {
                std::string key = "default-material";
                for (unsigned suffix = 2; std::find(output.binding_source.materials.begin(),
                                                    output.binding_source.materials.end(),
                                                    key) != output.binding_source.materials.end();
                     ++suffix)
                    key = "default-material-" + std::to_string(suffix);
                default_material = static_cast<std::uint32_t>(output.model.materials.size());
                PreparedModelMaterial material;
                material.name = key;
                output.model.materials.push_back(std::move(material));
                output.binding_source.materials.push_back(std::move(key));
            }
            primitive.material = default_material;
        }
    }
}

void prepare_skins(const cgltf_data& data, ModelPreparation& output)
{
    budget(data.skins_count <= model_limits::skins, "Model skin budget exceeded.");
    for (std::size_t i = 0; i < data.skins_count; ++i) {
        const auto& source = data.skins[i];
        budget(source.joints_count <= model_limits::skin_joints,
               "Model skin joint budget exceeded.");
        require(source.joints_count > 0, "Model skin has no joints.");
        std::vector<float> inverse_binds;
        if (source.inverse_bind_matrices) {
            const auto& accessor = *source.inverse_bind_matrices;
            require(accessor.count == source.joints_count && accessor.type == cgltf_type_mat4 &&
                        accessor.component_type == cgltf_component_type_r_32f &&
                        !accessor.normalized,
                    "Invalid Model inverse bind matrix accessor.");
            inverse_binds = floats(accessor, 16);
        }
        auto& skin = output.model.skins.emplace_back();
        skin.name = name(source.name);
        std::set<std::uint32_t> seen;
        for (std::size_t j = 0; j < source.joints_count; ++j) {
            require(source.joints[j], "Missing Model skin joint.");
            const auto node = index_of(data.nodes, source.joints[j]);
            require(node < data.nodes_count && seen.insert(node).second,
                    "Invalid or duplicate Model skin joint.");
            PreparedModelSkinJoint joint{node};
            if (!inverse_binds.empty())
                std::copy_n(inverse_binds.data() + j * 16, 16, joint.inverse_bind.begin());
            require(inverse_affine(joint.inverse_bind).has_value(),
                    "Model inverse bind matrix is non-finite or singular.");
            skin.joints.push_back(joint);
        }
    }
}

void include_point(PreparedModelBounds& bounds, Vec3 point)
{
    const std::array components{point.x, point.y, point.z};
    require(finite(components), "Model joint envelope exceeds finite bounds.");
    for (std::size_t axis = 0; axis < 3; ++axis) {
        bounds.min[axis] = std::min(bounds.min[axis], components[axis]);
        bounds.max[axis] = std::max(bounds.max[axis], components[axis]);
    }
}

std::vector<PreparedModelJointEnvelope> prepare_joint_envelopes(const PreparedModelMesh& mesh,
                                                                const PreparedModelSkin& skin)
{
    std::map<std::uint32_t, PreparedModelJointEnvelope> envelopes;
    for (const auto& primitive : mesh.primitives) {
        require(primitive.has_skin_weights, "Skinned Model primitive is missing joint weights.");
        for (const auto& vertex : primitive.vertices) {
            for (std::size_t i = 0; i < 4; ++i) {
                const auto joint = vertex.joints[i];
                require(joint < skin.joints.size(),
                        "Model vertex joint index exceeds skin joint count.");
                if (vertex.weights[i] == 0)
                    continue;
                const auto point =
                    transform_point(skin.joints[joint].inverse_bind,
                                    {vertex.position[0], vertex.position[1], vertex.position[2]});
                const std::array coordinates{point.x, point.y, point.z};
                auto& envelope =
                    envelopes
                        .try_emplace(joint,
                                     PreparedModelJointEnvelope{joint, {coordinates, coordinates}})
                        .first->second;
                include_point(envelope.rest, point);
            }
        }
        for (std::uint32_t target = 0; target < primitive.morph_deltas.size(); ++target) {
            for (const auto& delta : primitive.morph_deltas[target]) {
                const auto& vertex = primitive.vertices[delta.vertex];
                for (std::size_t i = 0; i < 4; ++i) {
                    if (vertex.weights[i] == 0)
                        continue;
                    const auto joint = vertex.joints[i];
                    const auto vector =
                        transform_vector(skin.joints[joint].inverse_bind,
                                         {delta.position[0], delta.position[1], delta.position[2]});
                    // Zero represents vertices absent from the sparse target.
                    if (vector != Vec3{})
                        include_point(envelopes.at(joint).morph_deltas[target], vector);
                }
            }
        }
    }
    std::vector<PreparedModelJointEnvelope> result;
    for (auto& [joint, envelope] : envelopes)
        result.push_back(std::move(envelope));
    return result;
}

void prepare_hierarchy(const cgltf_data& data, ModelPreparation& output)
{
    require(data.scenes_count || output.model.animation_only,
            "Model must contain at least one glTF scene.");
    budget(data.nodes_count <= model_limits::asset_nodes, "Model asset node budget exceeded.");
    budget(data.scenes_count <= model_limits::asset_scenes, "Model asset scene budget exceeded.");
    std::size_t remaining_memberships = max_scene_memberships;
    std::vector<std::optional<PreparedModelBounds>> bounds;
    bounds.reserve(output.model.meshes.size());
    for (const auto& mesh : output.model.meshes)
        bounds.push_back(prepared_model_mesh_bounds(mesh));
    if (data.scene)
        output.model.default_scene = index_of(data.scenes, data.scene);
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<PreparedModelJointEnvelope>>
        envelope_cache;
    for (std::size_t i = 0; i < data.nodes_count; ++i) {
        const auto& node = data.nodes[i];
        require(!node.has_mesh_gpu_instancing, "GPU instancing is unsupported.");
        require(node.mesh || (!node.skin && !node.weights_count),
                "Model skin or morph weights require a mesh.");
        const auto* ancestor = &node;
        std::size_t depth = 0;
        while (ancestor) {
            budget(++depth <= model_limits::hierarchy_depth,
                   "Model hierarchy is cyclic or exceeds depth 64.");
            ancestor = ancestor->parent;
        }
        PreparedModelNode prepared;
        prepared.name = name(node.name);
        require(!(node.has_matrix && (node.has_translation || node.has_rotation || node.has_scale)),
                "Model node cannot contain both matrix and TRS transforms.");
        if (node.has_rotation) {
            double norm = 0;
            for (const auto component : node.rotation)
                norm += static_cast<double>(component) * component;
            require(std::isfinite(norm) && std::abs(norm - 1) <= 1e-3,
                    "Model node rotation must be a finite unit quaternion.");
        }
        cgltf_node_transform_local(&node, prepared.local.data());
        require(inverse_affine(prepared.local).has_value(),
                "Model node transform is non-finite or degenerate.");
        ModelNodeMetadata metadata;
        if (node.has_matrix) {
            metadata.rest_transform = decompose_model_rest_matrix(prepared.local);
        } else {
            metadata.rest_transform = Transform{
                .position = {node.translation[0], node.translation[1], node.translation[2]},
                .rotation = {node.rotation[0], node.rotation[1], node.rotation[2],
                             node.rotation[3]},
                .scale = {node.scale[0], node.scale[1], node.scale[2]}};
            require(local_matrix(*metadata.rest_transform).has_value(),
                    "Model node TRS is non-finite or degenerate.");
            prepared.rest_trs = metadata.rest_transform;
            prepared.local = *local_matrix(*prepared.rest_trs);
        }
        metadata.decomposable = metadata.rest_transform.has_value();
        if (node.mesh) {
            prepared.mesh = index_of(data.meshes, node.mesh);
            metadata.local_bounds = bounds[*prepared.mesh];
            const auto& mesh = output.model.meshes[*prepared.mesh];
            require(!node.weights_count || node.weights_count == mesh.morph_targets.size(),
                    "Model node morph weight count mismatch.");
            if (node.weights_count) {
                prepared.morph_weights.assign(node.weights, node.weights + node.weights_count);
                require(finite(prepared.morph_weights), "Non-finite Model node morph weights.");
            }
            if (node.skin) {
                prepared.skin = index_of(data.skins, node.skin);
                const auto key = std::pair{*prepared.mesh, *prepared.skin};
                auto [cached, inserted] = envelope_cache.try_emplace(key);
                if (inserted)
                    cached->second =
                        prepare_joint_envelopes(mesh, output.model.skins[*prepared.skin]);
                prepared.joint_envelopes = cached->second;
            }
        }
        if (node.camera)
            metadata.camera = index_of(data.cameras, node.camera);
        for (std::size_t j = 0; j < node.children_count; ++j)
            prepared.children.push_back(index_of(data.nodes, node.children[j]));
        output.binding_source.nodes.push_back({prepared.name, prepared.children, prepared.mesh});
        output.model.nodes.push_back(std::move(prepared));
        output.nodes.push_back(metadata);
    }
    for (std::size_t i = 0; i < data.scenes_count; ++i) {
        const auto& scene = data.scenes[i];
        PreparedModelScene prepared;
        prepared.name = name(scene.name);
        std::set<std::uint32_t> visited;
        std::vector<const cgltf_node*> pending;
        for (std::size_t j = 0; j < scene.nodes_count; ++j) {
            require(!scene.nodes[j]->parent, "Model scene root has a parent.");
            prepared.roots.push_back(index_of(data.nodes, scene.nodes[j]));
            pending.push_back(scene.nodes[j]);
        }
        while (!pending.empty()) {
            const auto* node = pending.back();
            pending.pop_back();
            require(visited.insert(index_of(data.nodes, node)).second,
                    "Model scene repeats a node or contains a cycle.");
            budget(visited.size() <= model_limits::scene_nodes, "Model scene exceeds 512 nodes.");
            budget(remaining_memberships != 0, "Aggregate Model scene membership budget exceeded.");
            --remaining_memberships;
            for (std::size_t j = 0; j < node->children_count; ++j)
                pending.push_back(node->children[j]);
        }
        output.binding_source.scenes.push_back({prepared.name, prepared.roots});
        output.model.scenes.push_back(std::move(prepared));
    }
}

PreparedHumanoidRig prepare_humanoid(const cgltf_data& data, const ModelPreparation& output,
                                     const Json& source)
{
    const auto& bones = object(member(member(source, "humanoid"), "humanBones"));
    for (const auto& entry : bones.object_range()) {
        const auto& key = entry.key();
        require(key == "extras" || key == "extensions" ||
                    std::ranges::find(humanoid_bone_names, key) != humanoid_bone_names.end(),
                "Unknown VRM humanoid bone.");
    }
    PreparedHumanoidRig rig;
    std::set<std::uint32_t> mapped;
    for (const auto bone_name : humanoid_bone_names) {
        const auto* entry = json_access::member(bones, bone_name);
        if (!entry)
            continue;
        const auto node = json_index(*entry, "node", data.nodes_count);
        require(mapped.insert(node).second, "VRM humanoid maps multiple bones to one node.");
        const auto& rest = output.nodes[node].rest_transform;
        require(rest && rest->scale.x > 0 && rest->scale.y > 0 && rest->scale.z > 0,
                "VRM humanoid requires positive, decomposable rest scales.");
        // Compose rest orientations without inheriting nonuniform scale/shear.
        Mat4 orientation = identity_matrix;
        Mat4 world = identity_matrix;
        for (auto* ancestor = &data.nodes[node]; ancestor; ancestor = ancestor->parent) {
            const auto index = index_of(data.nodes, ancestor);
            const auto& local = output.nodes[index].rest_transform;
            require(local && local->scale.x > 0 && local->scale.y > 0 && local->scale.z > 0,
                    "VRM humanoid ancestors require positive, decomposable rest scales.");
            const auto rotation = local_matrix(Transform{.rotation = local->rotation});
            require(rotation.has_value(), "Invalid VRM humanoid rest orientation.");
            orientation = multiply(*rotation, orientation);
            world = multiply(output.model.nodes[index].local, world);
        }
        const auto world_rest = decompose_model_rest_matrix(orientation);
        require(world_rest.has_value(), "Invalid VRM humanoid world orientation.");
        rig.bones.emplace(bone_name,
                          PreparedHumanoidBone{node, rest->rotation, world_rest->rotation});
        if (bone_name == "hips")
            rig.rest_hips_height = world[13];
    }
    for (const auto required : required_humanoid_bones)
        require(rig.bones.contains(required), "VRM humanoid is missing a required core bone.");
    return rig;
}

constexpr std::array<std::string_view, 18> expression_presets{
    "happy",      "angry",  "sad",      "relaxed",  "surprised", "aa",
    "ih",         "ou",     "ee",       "oh",       "blink",     "blinkLeft",
    "blinkRight", "lookUp", "lookDown", "lookLeft", "lookRight", "neutral"};

template<class Visitor> void visit_expressions(const Json& source, Visitor visit)
{
    const auto& expressions = optional_object(source, "expressions");
    for (const auto* group : {"preset", "custom"}) {
        const auto& entries = optional_object(expressions, group);
        for (const auto& entry : entries.object_range()) {
            const auto& key = entry.key();
            if (key == "extensions" || key == "extras")
                continue;
            const bool preset =
                std::ranges::find(expression_presets, key) != expression_presets.end();
            require(!key.empty() && preset == (std::string_view(group) == "preset"),
                    "VRM expression name is not valid in its preset/custom group.");
            visit(key, object(entry.value()));
        }
    }
}

PreparedVrmMeta prepare_meta(const cgltf_data& data, const Json& source)
{
    PreparedVrmMeta result;
    result.name = json_string(source, "name");
    result.version = json_string(source, "version");
    result.copyright_information = json_string(source, "copyrightInformation");
    result.contact_information = json_string(source, "contactInformation");
    result.third_party_licenses = json_string(source, "thirdPartyLicenses");
    result.license_url = json_string(source, "licenseUrl");
    result.avatar_permission = json_string(source, "avatarPermission", result.avatar_permission);
    result.commercial_usage = json_string(source, "commercialUsage", result.commercial_usage);
    result.credit_notation = json_string(source, "creditNotation", result.credit_notation);
    result.modification = json_string(source, "modification", result.modification);
    result.other_license_url = json_string(source, "otherLicenseUrl");
    result.allow_excessively_violent_usage = json_bool(source, "allowExcessivelyViolentUsage");
    result.allow_excessively_sexual_usage = json_bool(source, "allowExcessivelySexualUsage");
    result.allow_political_or_religious_usage = json_bool(source, "allowPoliticalOrReligiousUsage");
    result.allow_antisocial_or_hate_usage = json_bool(source, "allowAntisocialOrHateUsage");
    result.allow_redistribution = json_bool(source, "allowRedistribution");
    for (const auto& value : optional_array(source, "authors").array_range()) {
        const auto text = json_access::get<std::string>(value);
        require(text.has_value(), "VRM meta author must be a string.");
        result.authors.push_back(*text);
    }
    for (const auto& value : optional_array(source, "references").array_range()) {
        const auto text = json_access::get<std::string>(value);
        require(text.has_value(), "VRM meta reference must be a string.");
        result.references.push_back(*text);
    }
    if (source.contains("thumbnailImage"))
        result.thumbnail_image = json_index(source, "thumbnailImage", data.images_count);
    require(!result.name.empty() && !result.authors.empty() && !result.license_url.empty(),
            "VRM meta requires name, authors and licenseUrl.");
    return result;
}

PreparedVrmExpression prepare_expression(const cgltf_data& data, const Json& source)
{
    PreparedVrmExpression expression;
    constexpr std::array<std::string_view, 3> overrides{"none", "block", "blend"};
    expression.is_binary = json_bool(source, "isBinary");
    expression.override_blink =
        json_enum(source, "overrideBlink", overrides, ModelExpressionOverride::None);
    expression.override_look_at =
        json_enum(source, "overrideLookAt", overrides, ModelExpressionOverride::None);
    expression.override_mouth =
        json_enum(source, "overrideMouth", overrides, ModelExpressionOverride::None);
    for (const auto& bind : optional_array(source, "morphTargetBinds").array_range()) {
        const auto node = json_index(bind, "node", data.nodes_count);
        const auto* mesh = data.nodes[node].mesh;
        require(mesh && mesh->primitives_count,
                "VRM morph expression targets a node without a mesh.");
        expression.morph_binds.push_back(
            {node, json_index(bind, "index", mesh->primitives[0].targets_count),
             json_number(member(bind, "weight"))});
    }
    for (const auto& bind : optional_array(source, "materialColorBinds").array_range()) {
        constexpr std::array<std::string_view, 6> types{
            "color", "emissionColor", "shadeColor", "matcapColor", "rimColor", "outlineColor"};
        member(bind, "type");
        expression.color_binds.push_back(
            {json_index(bind, "material", data.materials_count),
             json_enum(bind, "type", types, ModelExpressionColor::Color),
             json_vector<4>(member(bind, "targetValue"))});
    }
    for (const auto& bind : optional_array(source, "textureTransformBinds").array_range())
        expression.texture_binds.push_back({json_index(bind, "material", data.materials_count),
                                            json_vec2(bind, "scale", {1, 1}),
                                            json_vec2(bind, "offset")});
    return expression;
}

void prepare_vrm(const cgltf_data& data, ModelPreparation& output, const Json& source)
{
    auto& vrm = output.model.vrm.emplace();
    vrm.humanoid = prepare_humanoid(data, output, source);
    vrm.meta = prepare_meta(data, member(source, "meta"));
    visit_expressions(source, [&](const std::string& key, const Json& value) {
        require(vrm.expressions.emplace(key, prepare_expression(data, value)).second,
                "Duplicate VRM expression.");
    });
    if (source.contains("lookAt")) {
        const auto& authored = object(member(source, "lookAt"));
        auto& look = vrm.look_at.emplace();
        look.offset_from_head = json_vec3(authored, "offsetFromHeadBone");
        look.type =
            json_enum(authored, "type", std::array<std::string_view, 2>{"bone", "expression"},
                      ModelLookAtType::Bone);
        const auto range = [&](const char* key) {
            const auto& value = optional_object(authored, key);
            return PreparedLookAtRangeMap{
                json_number(value, "inputMaxValue", 90),
                json_number(value, "outputScale", look.type == ModelLookAtType::Bone ? 10 : 1)};
        };
        look.horizontal_inner = range("rangeMapHorizontalInner");
        look.horizontal_outer = range("rangeMapHorizontalOuter");
        look.vertical_down = range("rangeMapVerticalDown");
        look.vertical_up = range("rangeMapVerticalUp");
    }
    if (source.contains("firstPerson"))
        warn(output, "model.vrm_first_person_ignored", "VRM firstPerson metadata is ignored.");
}

void prepare_constraints(const cgltf_data& data, ModelPreparation& output)
{
    for (std::uint32_t node = 0; node < data.nodes_count; ++node) {
        const auto& source = data.nodes[node];
        const auto* extension =
            find_extension(source.extensions, source.extensions_count, "VRMC_node_constraint");
        if (!extension)
            continue;
        budget(output.model.constraints.size() < model_limits::constraints,
               "VRM node constraint budget exceeded.");
        const auto payload = extension_json(*extension);
        const auto& constraints = object(member(payload, "constraint"));
        require(unsigned(constraints.contains("roll")) + unsigned(constraints.contains("aim")) +
                        unsigned(constraints.contains("rotation")) ==
                    1,
                "VRM node constraint must select exactly one type.");
        PreparedModelConstraint constraint;
        constraint.node = node;
        const Json* value = nullptr;
        if (constraints.contains("roll")) {
            constraint.type = ModelConstraintType::Roll;
            value = &member(constraints, "roll");
            member(*value, "rollAxis");
            constraint.axis =
                json_enum(*value, "rollAxis", std::array<std::string_view, 3>{"X", "Y", "Z"},
                          ModelConstraintAxis::PositiveX);
        } else if (constraints.contains("aim")) {
            constraint.type = ModelConstraintType::Aim;
            value = &member(constraints, "aim");
            member(*value, "aimAxis");
            constraint.axis =
                json_enum(*value, "aimAxis",
                          std::array<std::string_view, 6>{"PositiveX", "PositiveY", "PositiveZ",
                                                          "NegativeX", "NegativeY", "NegativeZ"},
                          ModelConstraintAxis::PositiveX);
        } else {
            constraint.type = ModelConstraintType::Rotation;
            value = &member(constraints, "rotation");
        }
        constraint.source = json_index(*value, "source", data.nodes_count);
        constraint.weight = json_number(*value, "weight", 1);
        output.model.constraints.push_back(constraint);
    }
}

std::vector<std::uint32_t> json_indices(const Json& source, const char* key, std::size_t count)
{
    std::vector<std::uint32_t> result;
    const auto& values = optional_array(source, key);
    require(values.size() <= count, "VRM index list exceeds its catalogue.");
    std::set<std::uint32_t> unique;
    for (const auto& value : values.array_range()) {
        const auto index = json_index(value, count);
        require(unique.insert(index).second, "Duplicate VRM index.");
        result.push_back(index);
    }
    return result;
}

PreparedSpringCollider prepare_collider(const cgltf_data& data, const Json& source)
{
    PreparedSpringCollider collider;
    collider.node = json_index(source, "node", data.nodes_count);
    const auto& extensions = optional_object(source, "extensions");
    const bool extended = extensions.contains("VRMC_springBone_extended_collider");
    const Json* shape = nullptr;
    if (extended) {
        const auto& extension = object(member(extensions, "VRMC_springBone_extended_collider"));
        require_version(extension);
        shape = &object(member(extension, "shape"));
    } else {
        shape = &object(member(source, "shape"));
    }
    require(unsigned(shape->contains("sphere")) + unsigned(shape->contains("capsule")) +
                    unsigned(shape->contains("plane")) ==
                1,
            "VRM collider must select exactly one shape.");
    const Json* value = nullptr;
    if (shape->contains("sphere")) {
        value = &object(member(*shape, "sphere"));
    } else if (shape->contains("capsule")) {
        collider.type = ModelSpringColliderType::Capsule;
        value = &object(member(*shape, "capsule"));
        collider.tail = json_vec3(*value, "tail");
    } else {
        require(extended, "Plane collider requires VRMC_springBone_extended_collider.");
        collider.type = ModelSpringColliderType::Plane;
        value = &object(member(*shape, "plane"));
        collider.normal = json_vec3(*value, "normal", {0, 0, 1});
        const auto length = std::hypot(collider.normal.x, collider.normal.y, collider.normal.z);
        require(std::abs(length - 1) <= 1e-3f, "VRM plane collider normal must be normalized.");
    }
    collider.offset = json_vec3(*value, "offset");
    if (collider.type != ModelSpringColliderType::Plane) {
        collider.radius = json_number(*value, "radius", 0);
        collider.inside = json_bool(*value, "inside");
        require(extended || !collider.inside,
                "Inside collider requires the extended collider extension.");
    }
    return collider;
}

void prepare_springs(const cgltf_data& data, ModelPreparation& output, const Json& source)
{
    auto& bones = output.model.spring_bones.emplace();
    const auto& colliders = optional_array(source, "colliders");
    const auto& groups = optional_array(source, "colliderGroups");
    const auto& springs = optional_array(source, "springs");
    budget(colliders.size() <= model_limits::spring_colliders, "VRM collider budget exceeded.");
    budget(groups.size() <= model_limits::spring_collider_groups,
           "VRM collider group budget exceeded.");
    budget(springs.size() <= model_limits::springs, "VRM spring budget exceeded.");
    for (const auto& collider : colliders.array_range())
        bones.colliders.push_back(prepare_collider(data, collider));
    for (const auto& group : groups.array_range())
        bones.collider_groups.push_back(
            {json_string(group, "name"), json_indices(group, "colliders", bones.colliders.size())});
    std::size_t joint_count = 0, pair_count = 0;
    for (const auto& source_spring : springs.array_range()) {
        PreparedSpring spring;
        spring.name = json_string(source_spring, "name");
        if (source_spring.contains("center"))
            spring.center = json_index(source_spring, "center", data.nodes_count);
        spring.collider_groups = json_indices(source_spring, "colliderGroups", groups.size());
        const auto& joints = optional_array(source_spring, "joints");
        budget(joints.size() <= model_limits::spring_joints - joint_count,
               "VRM spring joint budget exceeded.");
        joint_count += joints.size();
        for (const auto group : spring.collider_groups) {
            pair_count += joints.size() * bones.collider_groups[group].colliders.size();
            budget(pair_count <= model_limits::spring_interactions,
                   "VRM expanded joint/collider pair budget exceeded.");
        }
        for (const auto& value : joints.array_range()) {
            spring.joints.push_back(
                {json_index(value, "node", data.nodes_count), json_number(value, "hitRadius", 0),
                 json_number(value, "stiffness", 1), json_number(value, "gravityPower", 0),
                 json_vec3(value, "gravityDir", {0, -1, 0}),
                 json_number(value, "dragForce", 0.5f)});
        }
        bones.springs.push_back(std::move(spring));
    }
}

struct VrmaChannels {
    std::map<std::uint32_t, std::string> expressions;
    std::optional<std::uint32_t> look_at;
    std::set<std::uint32_t> bones;
};

VrmaChannels prepare_vrma(const cgltf_data& data, ModelPreparation& output, const Json& source)
{
    auto& vrma = output.model.vrma.emplace();
    vrma.humanoid = prepare_humanoid(data, output, source);
    VrmaChannels channels;
    for (const auto& [bone, entry] : vrma.humanoid.bones)
        channels.bones.insert(entry.node);
    visit_expressions(source, [&](const std::string& key, const Json& value) {
        const auto node = json_index(value, "node", data.nodes_count);
        require(!channels.bones.contains(node) && channels.expressions.emplace(node, key).second,
                "VRMA expression nodes must be distinct from bone and other expression nodes.");
    });
    if (source.contains("lookAt")) {
        channels.look_at = json_index(member(source, "lookAt"), "node", data.nodes_count);
        require(!channels.bones.contains(*channels.look_at) &&
                    !channels.expressions.contains(*channels.look_at),
                "VRMA look-at node must be distinct from bone and expression nodes.");
    }
    require(data.meshes_count == 0 && data.animations_count > 0,
            "VRMA requires an animation-only source with animation tracks.");
    return channels;
}

void prepare_clips(const cgltf_data& data, ModelPreparation& output,
                   const std::optional<VrmaChannels>& vrma_channels)
{
    budget(data.animations_count <= model_limits::clips, "Model clip budget exceeded.");
    if (!data.animations_count)
        return;
    budget(data.scenes_count <= max_scene_clip_pairs / data.animations_count,
           "Aggregate Model scene/clip metadata budget exceeded.");
    // Build the inverse incidence once, and visit each written root once per
    // clip, instead of scanning all scenes for every animation channel.
    std::map<std::uint32_t, std::vector<std::uint32_t>> root_scenes;
    for (std::uint32_t scene = 0; scene < output.model.scenes.size(); ++scene)
        for (const auto root : output.model.scenes[scene].roots)
            root_scenes[root].push_back(scene);
    std::size_t remaining_root_memberships = max_clip_root_memberships;
    std::vector<std::uint32_t> node_roots(data.nodes_count);
    for (std::uint32_t n = 0; n < data.nodes_count; ++n) {
        auto* root = &data.nodes[n];
        while (root->parent)
            root = root->parent;
        node_roots[n] = index_of(data.nodes, root);
    }
    // Shared/sparse accessors can amplify a small input many times. Bound the
    // expanded host keyframe storage independently of the encoded source size.
    std::size_t remaining_key_bytes = model_limits::source_bytes * 4;
    for (std::size_t i = 0; i < data.animations_count; ++i) {
        const auto& animation = data.animations[i];
        ModelClipMetadata clip;
        clip.name = name(animation.name);
        PreparedVrmaClip vrma_clip;
        vrma_clip.name = clip.name;
        clip.scene_roots.resize(data.scenes_count);
        std::set<std::pair<std::uint32_t, ModelChannelPath>> written;
        std::map<ModelMorphChannel, ModelMorphTrack> morph_tracks;
        std::set<std::uint32_t> written_roots;
        std::set<std::uint32_t> morph_nodes;
        const auto mark_root = [&](std::uint32_t root_index) {
            if (written_roots.insert(root_index).second) {
                if (const auto found = root_scenes.find(root_index); found != root_scenes.end()) {
                    budget(found->second.size() <= remaining_root_memberships,
                           "Aggregate Model clip root coupling budget exceeded.");
                    remaining_root_memberships -= found->second.size();
                    for (const auto scene : found->second)
                        clip.scene_roots[scene].push_back(root_index);
                }
            }
        };
        for (std::size_t j = 0; j < animation.channels_count; ++j) {
            const auto& channel = animation.channels[j];
            require(channel.target_node && channel.sampler && channel.sampler->input &&
                        channel.sampler->output,
                    "Model animation channel has a missing target or sampler.");
            ModelClipChannel prepared{};
            prepared.node = index_of(data.nodes, channel.target_node);
            const bool morph = channel.target_path == cgltf_animation_path_type_weights;
            const std::string* vrma_expression = nullptr;
            bool vrma_look_at = false;
            if (vrma_channels) {
                if (const auto found = vrma_channels->expressions.find(prepared.node);
                    found != vrma_channels->expressions.end()) {
                    vrma_expression = &found->second;
                    require(channel.target_path == cgltf_animation_path_type_translation,
                            "VRMA expression channels must animate translation.");
                } else if (vrma_channels->look_at == prepared.node) {
                    vrma_look_at = true;
                    require(channel.target_path == cgltf_animation_path_type_rotation,
                            "VRMA look-at channels must animate rotation.");
                } else {
                    require(vrma_channels->bones.contains(prepared.node) && !morph,
                            "VRMA animation targets an unmapped node or invalid channel.");
                }
            }
            require(morph || vrma_expression || vrma_look_at ||
                        output.nodes[prepared.node].decomposable,
                    "TRS animation targets a sheared model node.");
            std::size_t components = 3;
            switch (channel.target_path) {
            case cgltf_animation_path_type_translation:
                prepared.path = ModelChannelPath::Translation;
                break;
            case cgltf_animation_path_type_rotation:
                prepared.path = ModelChannelPath::Rotation;
                components = 4;
                break;
            case cgltf_animation_path_type_scale:
                prepared.path = ModelChannelPath::Scale;
                break;
            case cgltf_animation_path_type_weights:
                require(output.model.nodes[prepared.node].mesh.has_value(),
                        "Model morph animation targets a node without a mesh.");
                components = output.model.meshes[*output.model.nodes[prepared.node].mesh]
                                 .morph_targets.size();
                require(components != 0, "Model morph animation targets a mesh without morphs.");
                break;
            default:
                reject("model.unsupported_channel", "Unsupported model animation channel.");
            }
            require(morph ? morph_nodes.insert(prepared.node).second
                          : written.emplace(prepared.node, prepared.path).second,
                    "Model clip writes the same node channel more than once.");
            const auto& sampler = *channel.sampler;
            std::size_t multiplier = 1;
            switch (sampler.interpolation) {
            case cgltf_interpolation_type_step:
                prepared.interpolation = ModelInterpolation::Step;
                break;
            case cgltf_interpolation_type_linear:
                prepared.interpolation = ModelInterpolation::Linear;
                break;
            case cgltf_interpolation_type_cubic_spline:
                prepared.interpolation = ModelInterpolation::CubicSpline;
                multiplier = 3;
                break;
            default:
                reject("model.invalid_clip", "Invalid model clip interpolation.");
            }
            budget(sampler.input->count <= model_limits::channel_keys,
                   "Model clip channel exceeds 16,384 keys.");
            // glTF permits normalized integer animation rotations. Decode them
            // through the same accessor path as float keys (including sparse
            // overrides), rather than requiring an exporter to rewrite them.
            const auto output_type = sampler.output->component_type;
            const bool integer_rotation = !morph && prepared.path == ModelChannelPath::Rotation &&
                                          sampler.output->normalized && multiplier == 1 &&
                                          (output_type == cgltf_component_type_r_8 ||
                                           output_type == cgltf_component_type_r_8u ||
                                           output_type == cgltf_component_type_r_16 ||
                                           output_type == cgltf_component_type_r_16u);
            require(
                sampler.input->component_type == cgltf_component_type_r_32f &&
                    !sampler.input->normalized &&
                    ((output_type == cgltf_component_type_r_32f && !sampler.output->normalized) ||
                     integer_rotation) &&
                    sampler.output->count ==
                        sampler.input->count * multiplier * (morph ? components : 1),
                "Invalid model clip sampler accessors.");
            const auto bytes =
                sampler.input->count * (morph ? components * sizeof(ModelMorphKeyframe)
                                              : (1 + multiplier * components) * sizeof(float));
            budget(bytes <= remaining_key_bytes, "Expanded Model clip data exceeds 256 MiB.");
            remaining_key_bytes -= bytes;
            prepared.times = floats(*sampler.input, 1);
            prepared.values = floats(*sampler.output, morph ? 1 : components);
            if (!morph && prepared.path == ModelChannelPath::Rotation) {
                for (std::size_t key = 0; key < prepared.times.size(); ++key) {
                    const auto start = (key * multiplier + (multiplier == 3 ? 1 : 0)) * 4;
                    double norm = 0;
                    for (std::size_t component = 0; component < 4; ++component)
                        norm += static_cast<double>(prepared.values[start + component]) *
                                prepared.values[start + component];
                    // A quantized unit quaternion can be slightly off the
                    // unit sphere. Bound the rounding error, then restore unit
                    // length before handing it to either the Ozz or VRMA path.
                    const double tolerance =
                        integer_rotation && (output_type == cgltf_component_type_r_8 ||
                                             output_type == cgltf_component_type_r_8u)
                            ? 0.017
                            : 1e-3;
                    require(std::abs(norm - 1) <= tolerance,
                            "Model clip rotation keys must be finite unit quaternions.");
                    if (integer_rotation) {
                        const auto length = std::sqrt(norm);
                        for (std::size_t component = 0; component < 4; ++component)
                            prepared.values[start + component] =
                                static_cast<float>(prepared.values[start + component] / length);
                    }
                }
            }
            require(!prepared.times.empty() && prepared.times.front() >= 0 &&
                        std::adjacent_find(prepared.times.begin(), prepared.times.end(),
                                           std::greater_equal<float>{}) == prepared.times.end(),
                    "Model clip keyframe times must be nonnegative and strictly increasing.");
            clip.duration = std::max(clip.duration, prepared.times.back());
            if (vrma_expression) {
                PreparedVrmaExpressionTrack track;
                track.expression = *vrma_expression;
                track.interpolation = static_cast<ModelMorphInterpolation>(prepared.interpolation);
                for (std::size_t k = 0; k < prepared.times.size(); ++k) {
                    const auto offset = k * multiplier * 3;
                    ModelMorphKeyframe key{prepared.times[k], prepared.values[offset]};
                    if (multiplier == 3) {
                        key.in_tangent = key.value;
                        key.value = prepared.values[offset + 3];
                        key.out_tangent = prepared.values[offset + 6];
                    }
                    require(key.value >= 0 && key.value <= 1,
                            "VRMA expression X-translation must be in [0, 1].");
                    track.keys.push_back(key);
                }
                vrma_clip.expressions.push_back(std::move(track));
            } else if (vrma_look_at) {
                auto& track = vrma_clip.look_at.emplace();
                track.interpolation = static_cast<ModelMorphInterpolation>(prepared.interpolation);
                for (std::size_t k = 0; k < prepared.times.size(); ++k) {
                    const auto offset = k * multiplier * 4;
                    const auto value = offset + (multiplier == 3 ? 4 : 0);
                    PreparedVrmaRotationKey key{
                        .time = prepared.times[k],
                        .value = {prepared.values[value], prepared.values[value + 1],
                                  prepared.values[value + 2], prepared.values[value + 3]}};
                    if (multiplier == 3) {
                        std::copy_n(prepared.values.begin() + offset, 4, key.in_tangent.begin());
                        std::copy_n(prepared.values.begin() + offset + 8, 4,
                                    key.out_tangent.begin());
                    }
                    track.keys.push_back(key);
                }
            } else if (morph) {
                mark_root(node_roots[prepared.node]);
                for (std::uint32_t target = 0; target < components; ++target) {
                    ModelMorphTrack track{
                        prepared.node,
                        target,
                        static_cast<ModelMorphInterpolation>(prepared.interpolation),
                        {}};
                    for (std::size_t k = 0; k < prepared.times.size(); ++k) {
                        const auto offset = k * multiplier * components + target;
                        ModelMorphKeyframe key{prepared.times[k], prepared.values[offset]};
                        if (multiplier == 3) {
                            key.in_tangent = key.value;
                            key.value = prepared.values[offset + components];
                            key.out_tangent = prepared.values[offset + 2 * components];
                        }
                        track.keys.push_back(key);
                    }
                    morph_tracks.emplace(ModelMorphChannel{prepared.node, target},
                                         std::move(track));
                }
            } else {
                mark_root(node_roots[prepared.node]);
                clip.channels.push_back(std::move(prepared));
            }
        }
        for (auto& [channel, track] : morph_tracks)
            clip.morph_tracks.push_back(std::move(track));
        if (vrma_channels) {
            require(!clip.channels.empty() || !vrma_clip.expressions.empty() || vrma_clip.look_at,
                    "VRMA clip has no channels.");
            vrma_clip.duration = clip.duration;
            if (!clip.channels.empty()) {
                vrma_clip.model_clip = static_cast<std::uint32_t>(output.clips.size());
                output.clips.push_back(std::move(clip));
            }
            output.model.vrma->clips.push_back(std::move(vrma_clip));
            continue;
        }
        require(!clip.channels.empty() || !clip.morph_tracks.empty(),
                "Model clip has no channels.");
        for (std::size_t scene = 0; scene < clip.scene_roots.size(); ++scene)
            if (!clip.scene_roots[scene].empty())
                output.binding_source.scenes[scene].clips.push_back(static_cast<std::uint32_t>(i));
        output.binding_source.clips.push_back(clip.name);
        output.clips.push_back(std::move(clip));
    }
}

void prepare_cameras(const cgltf_data& data, ModelPreparation& output)
{
    for (std::size_t i = 0; i < data.cameras_count; ++i) {
        const auto& camera = data.cameras[i];
        ModelCameraMetadata result;
        result.name = name(camera.name);
        result.perspective = camera.type == cgltf_camera_type_perspective;
        if (result.perspective) {
            const auto& p = camera.data.perspective;
            result.yfov = p.yfov;
            result.znear = p.znear;
            if (p.has_zfar)
                result.zfar = p.zfar;
            if (p.has_aspect_ratio)
                result.aspect_ratio = p.aspect_ratio;
            require(
                std::isfinite(p.yfov) && p.yfov > 0 && p.yfov < 3.141592654f && p.znear > 0 &&
                    (!p.has_aspect_ratio || (std::isfinite(p.aspect_ratio) && p.aspect_ratio > 0)),
                "Invalid perspective model camera.");
        } else {
            require(camera.type == cgltf_camera_type_orthographic, "Invalid model camera type.");
            const auto& o = camera.data.orthographic;
            result.xmag = o.xmag;
            result.ymag = o.ymag;
            result.znear = o.znear;
            result.zfar = o.zfar;
            require(std::isfinite(o.xmag) && std::isfinite(o.ymag) && o.xmag > 0 && o.ymag > 0 &&
                        o.znear >= 0,
                    "Invalid orthographic model camera.");
        }
        require(std::isfinite(result.znear) &&
                    (!result.zfar || (std::isfinite(*result.zfar) && *result.zfar > result.znear)),
                "Invalid model camera depth range.");
        output.cameras.push_back(std::move(result));
    }
}

ModelPreparation prepare(const fs::path& source, const fs::path& boundary)
{
    auto extension = source.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    require(extension == ".gltf" || extension == ".glb" || extension == ".vrm" ||
                extension == ".vrma",
            "Model source must be .gltf, .glb, .vrm or .vrma.");
    const bool glb = extension != ".gltf";
    auto absolute = fs::absolute(source).lexically_normal();
    const auto canonical_boundary = fs::canonical(boundary);
    // The boundary may itself be reached through a symlink (macOS /tmp), while links below it
    // stay forbidden. Rebase the source so only the part below the boundary is inspected.
    if (const auto below = absolute.lexically_relative(fs::absolute(boundary).lexically_normal());
        !below.empty() && *below.begin() != "..")
        absolute = canonical_boundary / below;
    SourceReader reader{
        absolute.parent_path(), canonical_boundary, glb, model_limits::source_bytes, {}};
    const auto root = read_file(absolute, reader.boundary, reader.remaining);
    ModelPreparation output;
    output.source_hash = hash(root);
    ParseMemory memory;
    cgltf_options options{};
    options.type = glb ? cgltf_file_type_glb : cgltf_file_type_gltf;
    options.memory = {ParseMemory::allocate, ParseMemory::release, &memory};
    cgltf_data* raw = nullptr;
    const auto parsed = cgltf_parse(&options, root.data(), root.size(), &raw);
    require(parsed == cgltf_result_success && raw, "Malformed or over-budget glTF source.");
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(raw, cgltf_free);
    require(data->asset.version && std::string_view(data->asset.version) == "2.0",
            "Only glTF 2.0 sources are supported.");
    budget(data->skins_count <= model_limits::skins, "Model skin budget exceeded.");
    const auto supported = [](std::string_view extension_name) {
        return extension_name == "KHR_materials_unlit" ||
               extension_name == "KHR_texture_transform" ||
               extension_name == "KHR_materials_emissive_strength" ||
               extension_name == "VRMC_vrm" || extension_name == "VRMC_vrm_animation" ||
               extension_name == "VRMC_materials_mtoon" || extension_name == "VRMC_springBone" ||
               extension_name == "VRMC_springBone_extended_collider" ||
               extension_name == "VRMC_node_constraint";
    };
    if (root_extension(*data, "VRM"))
        reject("model.unsupported_vrm_version", "Legacy VRM 0.x is unsupported.");
    const auto* vrm = root_extension(*data, "VRMC_vrm");
    const auto* vrma = root_extension(*data, "VRMC_vrm_animation");
    require(!(vrm && vrma), "Model cannot contain both VRM and VRMA root extensions.");
    require(extension != ".vrm" || vrm, ".vrm requires VRMC_vrm 1.0.");
    require(extension != ".vrma" || vrma, ".vrma requires VRMC_vrm_animation 1.0.");
    output.model.animation_only = vrma != nullptr;
    for (std::size_t i = 0; i < data->extensions_required_count; ++i) {
        const std::string_view extension(data->extensions_required[i]);
        if (extension == "VRM")
            reject("model.unsupported_vrm_version", "Legacy VRM 0.x is unsupported.");
        if (!supported(extension))
            reject("model.unsupported_extension",
                   "Unsupported required glTF extension: " + std::string(extension));
    }
    for (std::size_t i = 0; i < data->extensions_used_count; ++i) {
        const std::string_view used(data->extensions_used[i]);
        if (used == "VRM")
            reject("model.unsupported_vrm_version", "Legacy VRM 0.x is unsupported.");
        require(used != "KHR_draco_mesh_compression" && used != "EXT_meshopt_compression",
                "Compressed model geometry is unsupported.");
        if (!supported(used))
            warn(output, "model.ignored_extension",
                 "Optional extension ignored: " + std::string(used));
    }
    std::vector<std::vector<std::byte>> decoded_buffers;
    std::size_t buffer_budget = model_limits::source_bytes;
    for (std::size_t i = 0; i < data->buffers_count; ++i) {
        auto& buffer = data->buffers[i];
        budget(buffer.size <= buffer_budget, "Model buffer budget exceeded.");
        buffer_budget -= buffer.size;
        if (buffer.uri) {
            const std::string_view uri(buffer.uri);
            if (uri.starts_with("data:")) {
                auto bytes = data_uri(uri, buffer.size);
                require(bytes.size() == buffer.size, "Model buffer data URI size mismatch.");
                decoded_buffers.push_back(std::move(bytes));
                buffer.data = decoded_buffers.back().data();
            } else {
                auto& dependency = reader.dependency(uri);
                require(buffer.size <= dependency.bytes.size(),
                        "Model buffer dependency is truncated.");
                buffer.data = dependency.bytes.data();
            }
        } else {
            require(glb && i == 0 && data->bin && buffer.size <= data->bin_size,
                    "Model buffer has no source or exceeds its GLB BIN chunk.");
            buffer.data = const_cast<void*>(data->bin);
        }
    }
    validate_accessors(*data);
    prepare_geometry(*data, output);
    prepare_skins(*data, output);
    prepare_hierarchy(*data, output);
    prepare_cameras(*data, output);
    prepare_images(*data, reader, output);
    prepare_materials(*data, output);
    if (vrm)
        prepare_vrm(*data, output, extension_json(*vrm));
    prepare_mouth_masks(output.model);
    std::optional<VrmaChannels> vrma_channels;
    if (vrma)
        vrma_channels = prepare_vrma(*data, output, extension_json(*vrma));
    if (const auto* springs = root_extension(*data, "VRMC_springBone"))
        prepare_springs(*data, output, extension_json(*springs));
    prepare_constraints(*data, output);
    prepare_clips(*data, output, vrma_channels);
    std::vector<std::vector<std::uint32_t>> mesh_slots;
    mesh_slots.reserve(output.model.meshes.size());
    for (const auto& mesh : output.model.meshes) {
        std::set<std::uint32_t> slots;
        for (const auto& primitive : mesh.primitives)
            if (primitive.material)
                slots.insert(*primitive.material);
        mesh_slots.emplace_back(slots.begin(), slots.end());
    }
    for (auto& scene : output.binding_source.scenes) {
        std::set<std::uint32_t> slots;
        auto pending = scene.roots;
        while (!pending.empty()) {
            const auto index = pending.back();
            pending.pop_back();
            const auto& node = output.model.nodes[index];
            if (node.mesh)
                slots.insert(mesh_slots[*node.mesh].begin(), mesh_slots[*node.mesh].end());
            pending.insert(pending.end(), node.children.begin(), node.children.end());
        }
        scene.materials.assign(slots.begin(), slots.end());
    }
    require(cgltf_validate(data.get()) == cgltf_result_success, "Invalid glTF structure.");
    // The same structural contract is checked at preparation and at the eventual player boundary.
    if (output.model.animation_only) {
        require(validate_prepared_vrma_source(output.model, output.clips.size()),
                "Invalid VRMA prepared data.");
    } else if (const auto checked = encode_prepared_model(output.model); !checked) {
        if (prepared_model_requires_vrm(output.model))
            reject("model.invalid_source", checked.error().message);
        throw Failure{checked.error()};
    }
    std::string fingerprint = output.source_hash;
    for (auto& [relative, dependency] : reader.dependencies) {
        fingerprint +=
            ":" + std::to_string(relative.size()) + ":" + relative + dependency.content_hash;
        output.dependencies.push_back(std::move(dependency));
    }
    output.binding_source.source_revision = output.dependencies.empty()
                                                ? output.source_hash
                                                : hash(std::as_bytes(std::span(fingerprint)));
    return output;
}
} // namespace

core::DiagnosticResult<ResolvedModelOccurrence>
resolve_model_occurrence(const ModelPreparation& model,
                         std::span<const core::ModelBinding> bindings,
                         const ModelOccurrenceSelectors& selectors)
{
    using Output = core::DiagnosticResult<ResolvedModelOccurrence>;
    const auto failure = [](std::string code, std::string message) {
        return Output::failure({std::move(code), std::move(message)});
    };
    if (model.model.animation_only)
        return failure("model.animation_only_asset",
                       "Animation-only VRMA cannot be mounted as a Model.");
    const auto& source = model.binding_source;
    std::uint32_t scene_index;
    if (selectors.preview_scene) {
        if (*selectors.preview_scene >= model.model.scenes.size())
            return failure("model.scene_selection", "Model preview scene is out of range.");
        scene_index = *selectors.preview_scene;
    } else {
        const auto scene = resolve_model_scene(source, model.model.default_scene, selectors.scene,
                                               selectors.scene_ordinal);
        if (!scene)
            if (scene.error() == ModelBindingError::StaleRevision)
                return failure("model.scene_stale",
                               "Model scene ordinal needs review after source revision change.");
        if (!scene)
            return failure("model.scene_selection",
                           "Model scene is missing or ambiguous; select a unique glTF scene.");
        scene_index = scene.value();
    }
    auto subtrees = resolve_model_subtrees(source, bindings, scene_index, selectors.roots);
    if (!subtrees)
        return Output::failure(model_binding_diagnostic(subtrees.error()));
    ResolvedModelOccurrence result{scene_index, std::move(subtrees.value()), {}, {}, {}, {}};
    const std::set<std::uint32_t> selected(result.subtrees.nodes.begin(),
                                           result.subtrees.nodes.end());
    for (const auto node : selected) {
        const auto& prepared = model.model.nodes[node];
        if (prepared.skin)
            for (const auto& joint : model.model.skins[*prepared.skin].joints)
                if (!selected.contains(joint.node))
                    return failure("model.skin_joint_outside_roots",
                                   "Model roots must include the skin's joints.");
    }
    const auto resolve = [&](ModelBindingKind kind, const std::vector<std::string>& keys,
                             std::vector<std::uint32_t>& indices) -> std::optional<Diagnostic> {
        std::set<std::uint32_t> unique;
        for (const auto& key : keys) {
            const auto target = resolve_model_name(source, bindings, kind, result.scene, key);
            if (!target)
                return model_binding_diagnostic(target.error());
            if (!unique.insert(target.value().index).second)
                return model_binding_diagnostic(ModelBindingError::InvalidKey);
            indices.push_back(target.value().index);
        }
        return std::nullopt;
    };
    if (auto error =
            resolve(ModelBindingKind::Clip, selectors.excluded_clips, result.excluded_clips))
        return Output::failure(std::move(*error));
    if (auto error =
            resolve(ModelBindingKind::Node, selectors.node_overrides, result.node_overrides))
        return Output::failure(std::move(*error));
    if (auto error = resolve(ModelBindingKind::Material, selectors.texture_overrides,
                             result.texture_overrides))
        return Output::failure(std::move(*error));

    if (!result.texture_overrides.empty()) {
        std::set<std::uint32_t> materials;
        for (const auto node : selected)
            if (const auto mesh = model.model.nodes[node].mesh)
                for (const auto& primitive : model.model.meshes[*mesh].primitives)
                    if (primitive.material)
                        materials.insert(*primitive.material);
        for (const auto slot : result.texture_overrides)
            if (!materials.contains(slot))
                return failure("model.texture_override_outside_roots",
                               "A Model texture override targets an unselected material.");
    }
    if (selectors.root_transform_mode == ModelRootTransformMode::StageOwned) {
        if (result.subtrees.roots.size() != 1)
            return failure("model.stage_owned_root_count",
                           "A stage-owned Model must select exactly one root.");
        const auto root = result.subtrees.roots.front();
        if (root >= model.nodes.size() || !model.nodes[root].decomposable)
            return failure("model.stage_owned_root_matrix",
                           "A stage-owned Model root must have a decomposable rest transform.");
        for (const auto clip : source.scenes[result.scene].clips) {
            if (std::find(result.excluded_clips.begin(), result.excluded_clips.end(), clip) !=
                result.excluded_clips.end())
                continue;
            if (clip >= model.clips.size())
                return failure("model.clip_invalid", "Model clip metadata is incomplete.");
            for (const auto& channel : model.clips[clip].channels)
                if (channel.node == root)
                    return failure("model.stage_owned_root_clip",
                                   "A non-excluded Model Clip targets the stage-owned root.");
        }
        result.locked_root = root;
    }
    for (const auto node : result.node_overrides) {
        if (!selected.contains(node))
            return failure("model.node_override_outside_roots",
                           "A Model Node override targets an unselected subtree.");
        if (node == result.locked_root)
            return failure("model.stage_owned_root_override",
                           "A Model Node override targets the stage-owned root.");
        if (node >= model.nodes.size() || !model.nodes[node].decomposable)
            return failure("model.node_override_matrix",
                           "A Model Node override targets a non-decomposable rest transform.");
    }
    return Output::success(std::move(result));
}

core::DiagnosticResult<core::PreparedModelStaticOccurrence> lower_static_model_occurrence(
    const ModelPreparation& model, std::span<const core::ModelBinding> bindings,
    const ModelOccurrenceSelectors& selectors, std::span<const AuthoredModelNodeOverride> overrides)
{
    using Output = core::DiagnosticResult<core::PreparedModelStaticOccurrence>;
    const auto resolved = resolve_model_occurrence(model, bindings, selectors);
    if (!resolved)
        return Output::failure(resolved.error());
    const auto& occurrence = resolved.value();
    if (overrides.size() != selectors.node_overrides.size())
        return Output::failure(
            {"model.node_overrides_invalid", "Model override values are missing."});
    PreparedModelStaticOccurrence result{.scene = occurrence.scene,
                                         .roots = selectors.roots || occurrence.locked_root
                                                      ? std::optional(occurrence.subtrees.roots)
                                                      : std::nullopt,
                                         .stage_owned_root = occurrence.locked_root.has_value()};
    if (!prepared_model_morph_defaults(model.model, result))
        return Output::failure(
            {"model.morph_defaults_invalid", "Selected Model nodes have invalid morph defaults."});
    for (std::size_t i = 0; i < overrides.size(); ++i) {
        const auto& authored = overrides[i];
        const auto node = occurrence.node_overrides[i];
        if (authored.selector != selectors.node_overrides[i] || authored.transform.pivot ||
            authored.transform.billboard || !model.nodes[node].rest_transform)
            return Output::failure(
                {"model.node_overrides_invalid", "Model Node override must target local TRS."});
        const auto& rest = *model.nodes[node].rest_transform;
        const auto evaluated = authored.additive
                                   ? evaluate_transform(rest, {}, {}, {}, authored.transform, {})
                                   : evaluate_transform(rest, authored.transform, {}, {});
        if (!evaluated)
            return Output::failure(
                {"model.node_override_matrix", "Model Node override produces invalid TRS."});
        result.local_overrides.push_back({node, authored.transform, authored.additive});
    }
    return Output::success(std::move(result));
}

core::DiagnosticResult<std::vector<PreparedModelFile>>
prepare_model_files(std::string_view asset_id, const ModelPreparation& prepared)
{
    const auto& model = prepared.model;
    using Output = core::DiagnosticResult<std::vector<PreparedModelFile>>;
    if (model.clips.size() != prepared.clips.size())
        return Output::failure({"model.evaluator_unavailable",
                                "Animated Model preparation requires the Ozz converter."});
    auto encoded = core::encode_prepared_model(model);
    if (!encoded)
        return Output::failure(encoded.error());
    std::vector<PreparedModelFile> files;
    files.reserve(model.images.size() + 1);
    files.push_back({core::prepared_model_path(asset_id), std::move(encoded).value()});
    for (std::uint32_t index = 0; index < model.images.size(); ++index) {
        const auto& image = model.images[index];
        files.push_back({core::prepared_model_image_path(asset_id, index, image.mime_type),
                         prepared.images.at(index).bytes});
    }
    return Output::success(std::move(files));
}

core::DiagnosticResult<ModelPreparation> prepare_model_source(const fs::path& source,
                                                              const fs::path& boundary)
{
    using Output = core::DiagnosticResult<ModelPreparation>;
    try {
        return Output::success(prepare(source, boundary));
    } catch (const Failure& failure) {
        return Output::failure(failure.diagnostic.with_context(path_text(source)));
    } catch (const jsoncons::json_exception& error) {
        return Output::failure(
            {"model.invalid_source", error.what(), core::ErrorSeverity::Error, path_text(source)});
    } catch (const std::exception& error) {
        return Output::failure({"model.source_read_failed", error.what(),
                                core::ErrorSeverity::Error, path_text(source)});
    }
}

} // namespace noveltea::authoring
