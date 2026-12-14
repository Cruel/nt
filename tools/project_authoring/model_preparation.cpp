#include "model_preparation.hpp"
#include <noveltea/core/prepared_model_paths.hpp>

#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/prepared_model_codec.hpp>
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
        require(!image.mime_type || mime == image.mime_type, "Model image MIME type mismatch.");
        metadata.has_alpha = info.has_alpha;
        output.model.images.push_back({std::move(mime), info.width, info.height});
        metadata.bytes = std::move(bytes);
        output.images.push_back(std::move(metadata));
    }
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
    require(data.scenes_count, "Model must contain at least one glTF scene.");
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

void prepare_clips(const cgltf_data& data, ModelPreparation& output)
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
    std::map<std::uint32_t, std::vector<std::uint32_t>> mesh_roots;
    std::vector<std::uint32_t> node_roots(data.nodes_count);
    for (std::uint32_t n = 0; n < data.nodes_count; ++n) {
        auto* root = &data.nodes[n];
        while (root->parent)
            root = root->parent;
        node_roots[n] = index_of(data.nodes, root);
        if (output.model.nodes[n].mesh)
            mesh_roots[*output.model.nodes[n].mesh].push_back(node_roots[n]);
    }
    // Shared/sparse accessors can amplify a small input many times. Bound the
    // expanded host keyframe storage independently of the encoded source size.
    std::size_t remaining_key_bytes = model_limits::source_bytes * 4;
    for (std::size_t i = 0; i < data.animations_count; ++i) {
        const auto& animation = data.animations[i];
        ModelClipMetadata clip;
        clip.name = name(animation.name);
        clip.scene_roots.resize(data.scenes_count);
        std::set<std::pair<std::uint32_t, ModelChannelPath>> written;
        std::map<ModelMorphChannel, ModelMorphTrack> morph_tracks;
        std::set<std::uint32_t> written_roots;
        std::set<std::uint32_t> morph_nodes;
        std::set<std::uint32_t> marked_meshes;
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
            require(morph || output.nodes[prepared.node].decomposable,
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
            require(sampler.input->component_type == cgltf_component_type_r_32f &&
                        sampler.output->component_type == cgltf_component_type_r_32f &&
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
                    require(std::abs(norm - 1) <= 1e-3,
                            "Model clip rotation keys must be finite unit quaternions.");
                }
            }
            require(!prepared.times.empty() && prepared.times.front() >= 0 &&
                        std::adjacent_find(prepared.times.begin(), prepared.times.end(),
                                           std::greater_equal<float>{}) == prepared.times.end(),
                    "Model clip keyframe times must be nonnegative and strictly increasing.");
            clip.duration = std::max(clip.duration, prepared.times.back());
            if (morph) {
                const auto mesh = *output.model.nodes[prepared.node].mesh;
                if (marked_meshes.insert(mesh).second)
                    for (const auto root_index : mesh_roots.at(mesh))
                        mark_root(root_index);
                for (std::uint32_t target = 0; target < components; ++target) {
                    ModelMorphTrack track{
                        mesh,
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
                    const auto [existing, inserted] =
                        morph_tracks.try_emplace({mesh, target}, track);
                    require(inserted || existing->second == track,
                            "Model clip has conflicting channels for a shared morph mesh.");
                }
            } else {
                mark_root(node_roots[prepared.node]);
                clip.channels.push_back(std::move(prepared));
            }
        }
        for (auto& [channel, track] : morph_tracks)
            clip.morph_tracks.push_back(std::move(track));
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
    require(extension == ".gltf" || extension == ".glb", "Model source must be .gltf or .glb.");
    const bool glb = extension == ".glb";
    const auto absolute = fs::absolute(source).lexically_normal();
    SourceReader reader{
        absolute.parent_path(), fs::canonical(boundary), glb, model_limits::source_bytes, {}};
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
               extension_name == "KHR_materials_emissive_strength";
    };
    for (std::size_t i = 0; i < data->extensions_required_count; ++i) {
        const std::string_view extension(data->extensions_required[i]);
        if (!supported(extension))
            reject("model.unsupported_extension",
                   "Unsupported required glTF extension: " + std::string(extension));
    }
    for (std::size_t i = 0; i < data->extensions_used_count; ++i) {
        const std::string_view used(data->extensions_used[i]);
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
    prepare_clips(*data, output);
    prepare_cameras(*data, output);
    prepare_images(*data, reader, output);
    prepare_materials(*data, output);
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
    if (const auto checked = encode_prepared_model(output.model); !checked)
        throw Failure{checked.error()};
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
        return Output::failure({"model.morph_defaults_conflict",
                                "Selected nodes sharing a mesh have conflicting morph defaults."});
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
    } catch (const std::exception& error) {
        return Output::failure({"model.source_read_failed", error.what(),
                                core::ErrorSeverity::Error, path_text(source)});
    }
}

} // namespace noveltea::authoring
