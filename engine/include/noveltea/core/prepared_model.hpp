#pragma once

#include "noveltea/core/spatial_math.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace noveltea::core {

namespace model_limits {
inline constexpr std::size_t source_bytes = 64 * 1024 * 1024;
inline constexpr std::uint32_t primitive_vertices = 65536;
inline constexpr std::uint32_t vertices = 262144;
inline constexpr std::uint32_t indices = 786432;
inline constexpr std::uint32_t scene_nodes = 512;
inline constexpr std::uint32_t hierarchy_depth = 64;
inline constexpr std::uint32_t clips = 128;
inline constexpr std::uint32_t channel_keys = 16384;
inline constexpr std::uint32_t texture_slots = 64;
} // namespace model_limits

struct PreparedModelVertex {
    std::array<float, 3> position{};
    std::array<float, 3> normal{};
    std::array<float, 2> uv{};
    std::array<float, 4> color{1, 1, 1, 1};
    bool operator==(const PreparedModelVertex&) const = default;
};

struct PreparedModelBounds {
    std::array<float, 3> min{};
    std::array<float, 3> max{};
    bool operator==(const PreparedModelBounds&) const = default;
};

struct PreparedModelPrimitive {
    std::optional<std::uint32_t> material;
    std::vector<PreparedModelVertex> vertices;
    std::vector<std::uint32_t> indices;
    bool operator==(const PreparedModelPrimitive&) const = default;
};

struct PreparedModelMesh {
    std::vector<PreparedModelPrimitive> primitives;
    bool operator==(const PreparedModelMesh&) const = default;
};

enum class ModelAlphaMode : std::uint8_t {
    Opaque,
    Mask,
    Blend
};
enum class ModelWrap : std::uint8_t {
    Repeat,
    ClampToEdge,
    MirroredRepeat
};
enum class ModelFilter : std::uint8_t {
    Nearest,
    Linear
};
enum class ModelMipFilter : std::uint8_t {
    None,
    Nearest,
    Linear
};

struct PreparedModelTextureSlot {
    std::uint32_t image;
    ModelWrap wrap_u = ModelWrap::Repeat;
    ModelWrap wrap_v = ModelWrap::Repeat;
    ModelFilter min_filter = ModelFilter::Linear;
    ModelFilter mag_filter = ModelFilter::Linear;
    ModelMipFilter mip_filter = ModelMipFilter::Linear;
    std::array<float, 2> offset{};
    std::array<float, 2> scale{1, 1};
    float rotation = 0;
    bool operator==(const PreparedModelTextureSlot&) const = default;
};

struct PreparedModelMaterial {
    std::string name;
    std::array<float, 4> base_color{1, 1, 1, 1};
    ModelAlphaMode alpha_mode = ModelAlphaMode::Opaque;
    float alpha_cutoff = 0.5f;
    bool double_sided = false;
    std::optional<PreparedModelTextureSlot> base_color_texture;
    bool operator==(const PreparedModelMaterial&) const = default;
};

// Encoded image data is independent of vertex/index data. Base-color slots are sRGB.
struct PreparedModelImage {
    std::string mime_type;
    std::vector<std::byte> bytes;
    bool operator==(const PreparedModelImage&) const = default;
};

struct PreparedModelNode {
    std::string name;
    Mat4 local = identity_matrix;
    std::optional<std::uint32_t> mesh;
    std::vector<std::uint32_t> children;
    bool operator==(const PreparedModelNode&) const = default;
};

struct PreparedModelScene {
    std::string name;
    std::vector<std::uint32_t> roots;
    bool operator==(const PreparedModelScene&) const = default;
};

struct PreparedModel {
    std::optional<std::uint32_t> default_scene;
    std::vector<PreparedModelScene> scenes;
    std::vector<PreparedModelNode> nodes;
    std::vector<PreparedModelMesh> meshes;
    std::vector<PreparedModelMaterial> materials;
    std::vector<PreparedModelImage> images;
    bool operator==(const PreparedModel&) const = default;
};

// Local bounds cover the geometry attached to the node, not its descendants.
[[nodiscard]] std::optional<PreparedModelBounds>
prepared_model_mesh_bounds(const PreparedModelMesh& mesh);

} // namespace noveltea::core
