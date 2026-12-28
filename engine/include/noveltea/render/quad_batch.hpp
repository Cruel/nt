#pragma once
#ifndef NOVELTEA_RENDER_QUAD_BATCH_HPP
#define NOVELTEA_RENDER_QUAD_BATCH_HPP

#include "noveltea/core/spatial_math.hpp"
#include "noveltea/core/stage_node_attachment_registry.generated.hpp"
#include "noveltea/core/deformation_sample.hpp"
#include "noveltea/math/geometry.hpp"
#include "noveltea/render/grid_geometry.hpp"
#include "noveltea/render/material.hpp"
#include "noveltea/render/render_surface.hpp"
#include "noveltea/render/simulation_surface.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace noveltea {

struct ActiveTextLayout;
struct StageTextMaterialResources;

// Shaped text is retained by the Stage occurrence. Camera/parent transforms
// and reveal are sampled independently of shaping, in the same draw stream.
struct StageTextPaint {
    std::shared_ptr<const ActiveTextLayout> layout;
    std::array<float, 16> transform;
    double reveal = 1.0;
    double feather = 1.0;
    double time_seconds = 0.0;
    float opacity = 1.0f;
    bool world_depth = false;
    std::shared_ptr<StageTextMaterialResources> material_resources = nullptr;
    bool culled = false;
    bool source_range_reveal = false;
    bool linear_hdr = false;
};

enum class GameLayer : uint8_t {
    Background = 0,
    Main = 1,
    Foreground = 2,
    UIOverlay = 3,
    Count
};

struct Texture {
    uint16_t handle = UINT16_MAX;

    [[nodiscard]] bool valid() const { return handle != UINT16_MAX; }
};

struct MaterialUniformOverride {
    std::string name;
    ShaderUniformValue value;
    bool operator==(const MaterialUniformOverride&) const = default;
};

struct SimulationTextureSource {
    SimulationSurfaceLease lease;
    std::uint8_t attachment = 0;
    bool linear = false;

    auto operator<=>(const SimulationTextureSource& other) const noexcept
    {
        const auto key = [](const SimulationTextureSource& item) {
            return item.lease ? std::tuple{item.lease->surface.slot, item.lease->surface.generation,
                                           item.attachment, item.linear}
                              : std::tuple{std::uint16_t{UINT16_MAX}, std::uint64_t{0},
                                           item.attachment, item.linear};
        };
        return key(*this) <=> key(other);
    }
    bool operator==(const SimulationTextureSource& other) const noexcept
    {
        return (*this <=> other) == std::strong_ordering::equal;
    }
};

struct MaterialTextureOverride {
    std::string name;
    std::string source;
    std::optional<MaterialTextureSampler> sampler = std::nullopt;
    std::optional<SimulationTextureSource> simulation = std::nullopt;
    auto operator<=>(const MaterialTextureOverride&) const = default;
};

// One Particle Emitter's draw Material and pool, shared by every output that shows it.
struct ParticleDrawSource {
    MaterialId material;
    std::vector<MaterialUniformOverride> uniforms;
    std::vector<MaterialTextureOverride> textures;
    // Null or without a float format draws nothing.
    SimulationSurfaceLease pool;
    std::uint32_t capacity = 0;
    std::uint16_t fixed_fps = 60;
    bool local_space = true;
};

struct ParticleDraw {
    std::shared_ptr<const ParticleDrawSource> source;
    // Both lead to the space of the drawing view: world, or the batch's logical coordinates.
    core::Mat4 simulation = core::identity_matrix;
    core::Mat4 node = core::identity_matrix;
    // Camera right, camera up, and the viewer: a position with w 1, or a direction with w 0. The
    // w of camera up is negative where local y points down.
    std::array<float, 12> view{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    float opacity = 1;
};

// Logical Canvas coordinates grow downward.
inline constexpr std::array<float, 12> canvas_particle_view{1, 0, 0, 0, 0, -1, 0, -1, 0, 0, -1, 0};

struct EmissionDraw {
    Color tint{};
    float strength = 1;
    std::optional<Texture> mask = std::nullopt;
    stage_node_registry::VisualMaskChannel channel = stage_node_registry::default_emission_channel;
};

// A Visual Mask ready to bind. An invalid texture rejects the draw, so content never shows
// unmasked.
struct VisualMaskDraw {
    Texture texture{};
    // A live image instead of `texture`, resolved when its consumer view is known.
    std::optional<RenderSurface> surface = std::nullopt;
    // Rows to mask UV from (u, v, 1) across the drawn artwork, top-left origin, or from the
    // Node-local (x, y, 1) position. Deformed local masks use the displaced position.
    std::array<float, 3> u{};
    std::array<float, 3> v{};
    bool from_position = false;
    bool canvas_local = false;
    stage_node_registry::VisualMaskChannel channel =
        stage_node_registry::default_visual_mask_channel;
    stage_node_registry::VisualMaskCoverage coverage =
        stage_node_registry::default_visual_mask_coverage;
    bool invert = false;
    float cutoff = 0.5f;
    float feather = 0;
};

// A vertex displacement ready to bind, as fractions of the drawn quad so it follows every later
// transform of its corners. Input keeps using the corners.
struct DeformationDraw {
    // Weighted draws without a valid texture are rejected, never drawn at full strength.
    bool weighted = false;
    Texture weights{};
    stage_node_registry::InfluenceChannel channel = stage_node_registry::default_influence_channel;
    Vec2 offset{};                // Displacement now, at full strength.
    Vec2 reach{};                 // Largest displacement on each axis at any time.
    std::array<float, 3> lever{}; // From (u, v, 1) across the artwork. Strength is its square.
    // At most one is set. Each replaces the offset and lever, and a transform also the channel.
    std::optional<core::WeightedTransformSample> transform = std::nullopt;
    std::optional<core::CurveSample> curve = std::nullopt;
    float depth = 0;
    float depth_reach = 0;
    // Padded quad expressed in the unfiltered artwork's normalized coordinates.
    Rect artwork{0, 0, 1, 1};
};

struct QuadCommand {
    Rect rect{};
    Rect uv{0.0f, 0.0f, 1.0f, 1.0f};
    Color color{};
    Texture texture{};
    std::optional<Texture> video_alpha_mask;
    bool video_alpha_required = false;
    MaterialTextureSampler texture_sampler = MaterialTextureSampler::ClampLinear;
    MaterialId material{};
    std::vector<MaterialUniformOverride> material_uniform_overrides;
    std::vector<MaterialTextureOverride> material_texture_overrides;
    std::optional<float> time_seconds;
    std::array<float, 4> local_pointer{};
    std::array<float, 4> local_pointer_state{};
    std::optional<Texture> hotspot_mask;
    Rect hotspot_bounds{};
    Size hotspot_image_dimensions{};
    Size hotspot_mask_dimensions{};
    bool hotspot_hovered = false;
    bool hotspot_pressed = false;
    float depth = 0.0f;
    float rotation_degrees = 0.0f;
    Vec2 rotation_origin{};
    GameLayer layer = GameLayer::Main;
    // Stage sprites may have a full planar affine transform, including shear.
    // Corners are in logical target coordinates (TL, TR, BR, BL).
    std::optional<std::array<Vec2, 4>> affine_corners = std::nullopt;
    // A composited surface is already premultiplied. Its opaque handle must
    // be resolved through the current pass, never treated as an asset texture.
    std::optional<RenderSurface> surface_source = std::nullopt;
    std::optional<GridSize> grid = std::nullopt;
    std::optional<StageTextPaint> text = std::nullopt;
    // Exact analytic clip of an overlay, expressed in the owning quad's
    // normalized UV. Submitted as one triangle plus a degenerate triangle.
    std::optional<std::array<Vec2, 3>> overlay_triangle = std::nullopt;
    bool hotspot_unit_coverage = false;
    // Fixed-function only: every Stage quad shader already writes premultiplied color.
    stage_node_registry::BlendMode blend_mode = stage_node_registry::default_blend_mode;
    // Rows R, G, B, A over straight (r, g, b, a, 1). `color.a` applies after it.
    std::optional<std::array<float, 20>> color_matrix = std::nullopt;
    std::optional<EmissionDraw> emission = std::nullopt;
    std::optional<VisualMaskDraw> visual_mask = std::nullopt;
    // `texture` is a finished premultiplied renderer image, oriented like a surface.
    bool premultiplied_texture = false;
    // That image holds linear light. Set by the renderer, never by a producer.
    bool linear_texture = false;
    // Needs `grid`.
    std::optional<DeformationDraw> deformation = std::nullopt;
    // Replaces the quad. Only the blend mode, Visual Mask, clip and color alpha still apply.
    std::optional<ParticleDraw> particles = std::nullopt;
    // Axis-aligned clip in the batch's logical coordinates. An empty one draws nothing.
    std::optional<Rect> clip = std::nullopt;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    bool editor_wireframe = false;
#endif

    [[nodiscard]] bool is_hotspot_overlay() const noexcept
    {
        return hotspot_image_dimensions.width > 0.0f && hotspot_image_dimensions.height > 0.0f;
    }
};

// Maps a batch's logical coordinates to top-left raster pixels of its target.
struct QuadClipMap {
    Vec2 scale{1, 1};
    Vec2 offset{};

    [[nodiscard]] static QuadClipMap surface(Rect viewport, RenderSurfaceExtent extent) noexcept
    {
        const Vec2 scale{extent.width / viewport.width, extent.height / viewport.height};
        return {scale, {-viewport.x * scale.x, -viewport.y * scale.y}};
    }
};

class QuadBatch {
public:
    void clear() { m_commands.clear(); }
    void draw(QuadCommand command) { m_commands.push_back(std::move(command)); }

    void draw_colored_quad(Rect rect, Color color, float depth = 0.0f,
                           GameLayer layer = GameLayer::Main)
    {
        QuadCommand command;
        command.rect = rect;
        command.uv = {0.0f, 0.0f, 1.0f, 1.0f};
        command.color = color;
        command.depth = depth;
        command.layer = layer;
        m_commands.push_back(command);
    }

    void draw_textured_quad(Rect rect, Texture texture, Rect uv, Color color, float depth = 0.0f,
                            GameLayer layer = GameLayer::Main,
                            MaterialTextureSampler sampler = MaterialTextureSampler::ClampLinear)
    {
        QuadCommand command;
        command.rect = rect;
        command.uv = uv;
        command.color = color;
        command.texture = texture;
        command.texture_sampler = sampler;
        command.depth = depth;
        command.layer = layer;
        m_commands.push_back(command);
    }

    void draw_material_quad(Rect rect, MaterialId material, Color color, float depth = 0.0f,
                            GameLayer layer = GameLayer::Main)
    {
        QuadCommand command;
        command.rect = rect;
        command.uv = {0.0f, 0.0f, 1.0f, 1.0f};
        command.color = color;
        command.material = std::move(material);
        command.depth = depth;
        command.layer = layer;
        m_commands.push_back(std::move(command));
    }

    void draw_material_textured_quad(
        Rect rect, MaterialId material, Texture texture, Rect uv, Color color, float depth = 0.0f,
        GameLayer layer = GameLayer::Main, std::optional<float> time_seconds = std::nullopt,
        MaterialTextureSampler sampler = MaterialTextureSampler::ClampLinear)
    {
        QuadCommand command;
        command.rect = rect;
        command.uv = uv;
        command.color = color;
        command.texture = texture;
        command.texture_sampler = sampler;
        command.material = std::move(material);
        command.time_seconds = time_seconds;
        command.depth = depth;
        command.layer = layer;
        m_commands.push_back(std::move(command));
    }

    [[nodiscard]] const std::vector<QuadCommand>& commands() const { return m_commands; }
    [[nodiscard]] bool empty() const { return m_commands.empty(); }

private:
    std::vector<QuadCommand> m_commands;
};

} // namespace noveltea

#endif // NOVELTEA_RENDER_QUAD_BATCH_HPP
