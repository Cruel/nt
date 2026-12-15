#pragma once

#include "noveltea/core/spatial_math.hpp"
#include "noveltea/core/result.hpp"

#include <array>
#include <cstddef>
#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::core {

namespace model_limits {
inline constexpr std::size_t source_bytes = 64 * 1024 * 1024;
inline constexpr std::uint32_t primitive_vertices = 65536;
inline constexpr std::uint32_t vertices = 262144;
inline constexpr std::uint32_t indices = 786432;
inline constexpr std::uint32_t scene_nodes = 512;
inline constexpr std::uint32_t asset_scenes = 512;
// Ozz's runtime skeleton supports 1024 joints. Node identities are asset-global.
inline constexpr std::uint32_t asset_nodes = 1024;
inline constexpr std::uint32_t hierarchy_depth = 64;
inline constexpr std::uint32_t clips = 128;
inline constexpr std::uint32_t channel_keys = 16384;
inline constexpr std::uint32_t texture_slots = 64;
inline constexpr std::uint32_t skins = 64;
inline constexpr std::uint32_t skin_joints = 256;
inline constexpr std::uint32_t morph_targets = 64;
inline constexpr std::uint32_t sparse_morph_deltas = 1048576;
inline constexpr float morph_delta_epsilon = 1e-6f;
} // namespace model_limits

struct PreparedModelVertex {
    std::array<float, 3> position{};
    std::array<float, 3> normal{};
    std::array<float, 4> tangent{1, 0, 0, 1};
    std::array<float, 2> uv{};
    std::array<float, 4> color{1, 1, 1, 1};
    std::array<std::uint8_t, 4> joints{};
    std::array<float, 4> weights{1, 0, 0, 0};
    bool operator==(const PreparedModelVertex&) const = default;
};

struct PreparedModelBounds {
    std::array<float, 3> min{};
    std::array<float, 3> max{};
    bool operator==(const PreparedModelBounds&) const = default;
};

struct ModelMorphChannel {
    std::uint32_t node;
    std::uint32_t target;
    auto operator<=>(const ModelMorphChannel&) const = default;
};
using ModelMorphPose = std::map<ModelMorphChannel, float>;

enum class ModelMorphInterpolation : std::uint8_t {
    Step,
    Linear,
    CubicSpline
};
struct ModelMorphKeyframe {
    float time;
    float value;
    float in_tangent = 0.0f;
    float out_tangent = 0.0f;
    bool operator==(const ModelMorphKeyframe&) const = default;
};
struct ModelMorphTrack {
    std::uint32_t node;
    std::uint32_t target;
    ModelMorphInterpolation interpolation;
    std::vector<ModelMorphKeyframe> keys;
    bool operator==(const ModelMorphTrack&) const = default;
};

struct PreparedModelMorphDelta {
    std::uint32_t vertex;
    std::array<float, 3> position{};
    std::optional<std::array<float, 3>> normal = std::nullopt;
    std::optional<std::array<float, 3>> tangent = std::nullopt;
    bool operator==(const PreparedModelMorphDelta&) const = default;
};

struct PreparedModelMorphTarget {
    std::string name;
    float default_weight = 0;
    std::optional<PreparedModelBounds> position_deltas = std::nullopt;
    bool operator==(const PreparedModelMorphTarget&) const = default;
};

struct PreparedModelSkinJoint {
    std::uint32_t node;
    Mat4 inverse_bind = identity_matrix;
    bool operator==(const PreparedModelSkinJoint&) const = default;
};

struct PreparedModelSkin {
    std::string name;
    std::vector<PreparedModelSkinJoint> joints;
    bool operator==(const PreparedModelSkin&) const = default;
};

struct PreparedModelJointEnvelope {
    std::uint32_t joint;
    PreparedModelBounds rest;
    std::map<std::uint32_t, PreparedModelBounds> morph_deltas = {};
    bool operator==(const PreparedModelJointEnvelope&) const = default;
};

struct PreparedModelPrimitive {
    std::optional<std::uint32_t> material;
    std::vector<PreparedModelVertex> vertices;
    std::vector<std::uint32_t> indices;
    bool has_skin_weights = false;
    // Indexed by the owning mesh's target ordinal. Entries are vertex-sorted.
    std::vector<std::vector<PreparedModelMorphDelta>> morph_deltas = {};
    bool operator==(const PreparedModelPrimitive&) const = default;
};

// Computed once from immutable geometry during Model Asset admission.
struct PreparedModelPrimitiveBounds {
    PreparedModelBounds rest;
    std::vector<std::optional<PreparedModelBounds>> morph_deltas;
};

[[nodiscard]] std::optional<PreparedModelPrimitiveBounds>
prepared_model_primitive_bounds(const PreparedModelPrimitive& primitive);

struct PreparedModelMesh {
    std::vector<PreparedModelPrimitive> primitives;
    std::vector<PreparedModelMorphTarget> morph_targets = {};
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

enum class ModelTextureChannel : std::uint8_t {
    BaseColor,
    MetallicRoughness,
    Normal,
    Occlusion,
    Emissive
};

inline constexpr std::array model_texture_channels{
    ModelTextureChannel::BaseColor, ModelTextureChannel::MetallicRoughness,
    ModelTextureChannel::Normal, ModelTextureChannel::Occlusion, ModelTextureChannel::Emissive};

struct ModelTextureKey {
    std::uint32_t material;
    ModelTextureChannel channel = ModelTextureChannel::BaseColor;
    constexpr ModelTextureKey(std::uint32_t slot,
                              ModelTextureChannel semantic = ModelTextureChannel::BaseColor)
        : material(slot), channel(semantic)
    {
    }
    auto operator<=>(const ModelTextureKey&) const = default;
};

[[nodiscard]] constexpr std::string_view model_texture_channel_name(ModelTextureChannel channel)
{
    switch (channel) {
    case ModelTextureChannel::BaseColor:
        return "baseColor";
    case ModelTextureChannel::MetallicRoughness:
        return "metallicRoughness";
    case ModelTextureChannel::Normal:
        return "normal";
    case ModelTextureChannel::Occlusion:
        return "occlusion";
    case ModelTextureChannel::Emissive:
        return "emissive";
    }
    return {};
}

[[nodiscard]] constexpr std::optional<ModelTextureChannel>
parse_model_texture_channel(std::string_view name)
{
    for (auto channel : model_texture_channels)
        if (model_texture_channel_name(channel) == name)
            return channel;
    return std::nullopt;
}

struct PreparedModelMaterial {
    std::string name;
    std::array<float, 4> base_color{1, 1, 1, 1};
    ModelAlphaMode alpha_mode = ModelAlphaMode::Opaque;
    float alpha_cutoff = 0.5f;
    bool double_sided = false;
    std::optional<PreparedModelTextureSlot> base_color_texture;
    bool unlit = false;
    float metallic_factor = 1;
    float roughness_factor = 1;
    float normal_scale = 1;
    float occlusion_strength = 1;
    std::array<float, 3> emissive_factor{};
    std::optional<PreparedModelTextureSlot> metallic_roughness_texture = std::nullopt;
    std::optional<PreparedModelTextureSlot> normal_texture = std::nullopt;
    std::optional<PreparedModelTextureSlot> occlusion_texture = std::nullopt;
    std::optional<PreparedModelTextureSlot> emissive_texture = std::nullopt;

    static constexpr std::array texture_members{
        &PreparedModelMaterial::base_color_texture,
        &PreparedModelMaterial::metallic_roughness_texture, &PreparedModelMaterial::normal_texture,
        &PreparedModelMaterial::occlusion_texture, &PreparedModelMaterial::emissive_texture};
    [[nodiscard]] auto& texture(ModelTextureChannel channel)
    {
        return this->*texture_members[static_cast<std::size_t>(channel)];
    }
    [[nodiscard]] const auto& texture(ModelTextureChannel channel) const
    {
        return this->*texture_members[static_cast<std::size_t>(channel)];
    }
    bool operator==(const PreparedModelMaterial&) const = default;
};

// Encoded image data is independent of vertex/index data and semantic color space.
struct PreparedModelImage {
    std::string mime_type;
    std::uint32_t width, height;
    bool operator==(const PreparedModelImage&) const = default;
};

struct PreparedModelNode {
    std::string name;
    Mat4 local = identity_matrix;
    std::optional<std::uint32_t> mesh;
    std::vector<std::uint32_t> children;
    // glTF TRS-authored nodes retain their signed axes; matrix-authored nodes
    // are decomposed only when a channel write requires it.
    std::optional<Transform> rest_trs = std::nullopt;
    std::optional<std::uint32_t> skin = std::nullopt;
    std::vector<float> morph_weights = {};
    // Skin and mesh are independently shareable; envelopes belong to their pairing.
    std::vector<PreparedModelJointEnvelope> joint_envelopes = {};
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
    std::vector<std::vector<std::byte>> clips;
    std::vector<PreparedModelSkin> skins = {};
    bool operator==(const PreparedModel&) const = default;
};

// Local bounds cover the geometry attached to the node, not its descendants.
[[nodiscard]] std::optional<PreparedModelBounds>
prepared_model_mesh_bounds(const PreparedModelMesh& mesh);

// Exact TRS matrices only. Matrix-authored reflections use a canonical negative
// X scale; glTF-authored TRS retains its original signed axes on the host.
[[nodiscard]] std::optional<Transform> decompose_model_rest_matrix(const Mat4& matrix);

struct ModelNodeOverride {
    TransformOverride transform;
    bool additive = false;
    // Mixed sparse channel policies created by a committed Motion Track.
    // Applied after transform; empty for ordinary authored/desired overrides.
    TransformOverride additive_delta = {};
    bool operator==(const ModelNodeOverride&) const = default;
};

// Preserve the authored channel mask and blend until pose evaluation.
struct PreparedModelLocalOverride {
    std::uint32_t node;
    TransformOverride transform;
    bool additive = false;
    bool operator==(const PreparedModelLocalOverride&) const = default;
};

struct PreparedModelStaticOccurrence {
    std::uint32_t scene;
    // Absent selects the scene's original roots.
    std::optional<std::vector<std::uint32_t>> roots;
    bool stage_owned_root = false;
    std::vector<PreparedModelLocalOverride> local_overrides;
    bool operator==(const PreparedModelStaticOccurrence&) const = default;
};

[[nodiscard]] std::optional<ModelMorphPose>
prepared_model_morph_defaults(const PreparedModel& model,
                              const PreparedModelStaticOccurrence& occurrence);

[[nodiscard]] bool model_transform_mirrored(const Mat4& world);

struct PreparedModelNodePose {
    std::uint32_t node;
    Mat4 world;
    std::optional<PreparedModelBounds> world_bounds;
    bool mirrored = false;
    Mat4 local = identity_matrix;
    // Present when sampled channels have produced an exact signed TRS.
    std::optional<Transform> local_trs = std::nullopt;
};

struct PreparedModelStaticPose {
    std::vector<PreparedModelNodePose> nodes;
    std::optional<PreparedModelBounds> world_bounds;
};

// Compute once per immutable prepared mesh catalogue, not once per occurrence.
[[nodiscard]] std::vector<std::optional<PreparedModelBounds>>
prepared_model_geometry_bounds(const PreparedModel& model);

[[nodiscard]] std::optional<PreparedModelBounds>
transform_model_bounds(const PreparedModelBounds& bounds, const Mat4& world);

// Evaluates selected subtrees in parent-before-child order. Selected roots are
// relative to stage_world; import lowering owns any omitted ancestor transform.
// Clip masks, authored/desired overrides and replace/additive motion compose
// before hierarchy evaluation. An optional final disposable layer is for visual
// evaluation only; authoritative picking must omit it.
// The input model has already passed the strict Prepared Model decoder.
[[nodiscard]] DiagnosticResult<PreparedModelStaticPose>
evaluate_model_pose(const PreparedModel& model,
                    std::span<const std::optional<PreparedModelBounds>> mesh_bounds,
                    const PreparedModelStaticOccurrence& occurrence, const Mat4& stage_world,
                    std::span<const TransformOverride> clip_poses,
                    const std::map<std::uint32_t, ModelNodeOverride>& desired = {},
                    const std::map<std::uint32_t, TransformOverride>& motion_replace = {},
                    const std::map<std::uint32_t, TransformOverride>& motion_additive = {},
                    const std::map<std::uint32_t, TransformOverride>& disposable = {},
                    const ModelMorphPose& morphs = {});

[[nodiscard]] DiagnosticResult<PreparedModelStaticPose> evaluate_static_model_pose(
    const PreparedModel& model, std::span<const std::optional<PreparedModelBounds>> mesh_bounds,
    const PreparedModelStaticOccurrence& occurrence, const Mat4& stage_world);

} // namespace noveltea::core
