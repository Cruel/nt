#pragma once
#ifndef NOVELTEA_RENDER_STAGE_SURFACE_PASS_HPP
#define NOVELTEA_RENDER_STAGE_SURFACE_PASS_HPP

#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/render/quad_batch.hpp"
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
#include "noveltea/render/editor_gizmo.hpp"
#endif

namespace noveltea {

// One producer reservation per possible pooled surface. Layout contexts are
// assigned stable slots during Layout candidate admission, not at draw time.
inline constexpr std::uint16_t layout_surface_producer_capacity = 24;
inline constexpr std::uint16_t layout_surface_views_per_producer = 20;

struct ModelPbrDraw {
    std::array<float, 4> factors{1, 1, 1, 1};
    std::array<float, 3> emissive{};
    std::array<Texture, 5> textures{};
    std::array<bool, 5> linked{};
};

struct ModelMToonDraw {
    core::PreparedModelMToon parameters;
    std::array<Texture, 6> textures{};
};

struct ModelDrawBuffers {
    std::uint16_t vertices;
    std::uint16_t indices;
    core::ModelAlphaMode alpha_mode;
    float alpha_cutoff;
    bool double_sided;
    std::array<float, 4> uv_transform;
    float rotation;
    std::map<std::uint32_t, float> morph_weights = {};
    std::optional<ModelPbrDraw> pbr = std::nullopt;
    enum class VertexKind : std::uint8_t {
        Static,
        Dynamic
    };
    VertexKind vertex_kind = VertexKind::Static;
    // Candidate-local source and identity, retained through all camera/shadow passes.
    std::shared_ptr<const core::PreparedModelPrimitive> morph_source = {};
    // Expression weights attenuated per vertex by mouth_override * mouth_mask;
    // morph_weights are never attenuated. The same target may appear in both.
    std::map<std::uint32_t, float> masked_morph_weights = {};
    float mouth_override = 0;
    std::uint64_t revision = 0;
    std::uint64_t occurrence = 0;
    std::uint32_t node = 0;
    std::optional<std::uint32_t> skin = std::nullopt;
    std::shared_ptr<const std::vector<core::Mat4>> skin_matrices = {};
    Texture skin_texture{};
    std::array<float, 4> skin_params{0.5f, 1.f / 768.f, 0, 0};
    std::optional<ModelMToonDraw> mtoon = std::nullopt;
    std::optional<core::ModelMaterialExpressionSample> material_expression = std::nullopt;
};

struct WorldMeshCommand {
    core::WorldPrimitive shape;
    core::Mat4 world = core::identity_matrix;
    Rect uv{0, 0, 1, 1};
    Color color{};
    Texture texture{};
    MaterialTextureSampler texture_sampler = MaterialTextureSampler::ClampLinear;
    bool transparent = false;
    // Ignored unless the draw blends, so an opaque draw keeps its depth and coverage.
    core::StageBlendMode blend_mode = stage_node_registry::default_blend_mode;
    std::optional<core::ColorMatrix> color_matrix = std::nullopt;
    std::optional<EmissionDraw> emission = std::nullopt;
    std::optional<VisualMaskDraw> visual_mask = std::nullopt;
    std::optional<RenderSurface> surface_source;
    std::optional<StageTextPaint> text = std::nullopt;
    // Replaces the mesh. Only the blend mode, Visual Mask and color alpha still apply.
    std::optional<ParticleDraw> particles = std::nullopt;
    std::optional<ModelDrawBuffers> model = std::nullopt;
    // Renderer-owned HotspotOverlay binding; depth-tested without writing depth.
    std::optional<QuadCommand> hotspot_overlay = std::nullopt;
    // Shared occurrence parameter sample; the world shader consumes only the
    // Material identity and its uniform/texture overrides, not quad geometry.
    std::optional<QuadCommand> material_binding = std::nullopt;
    bool primitive_mesh = false;
    // Subdivides a planar shape. Boxes and Models ignore it.
    std::optional<GridSize> grid = std::nullopt;
    // Planes with a `grid` only. Every camera, shadow and outline pass draws the same shape.
    std::optional<DeformationDraw> deformation = std::nullopt;
    core::WorldShadowParticipation shadows{};
    core::LayoutClockDomain mtoon_clock = core::LayoutClockDomain::Gameplay;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    std::optional<core::StageOccurrenceId> editor_occurrence = std::nullopt;
    std::optional<std::uint32_t> editor_model_node = std::nullopt;
#endif
};

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
struct EditorWorldOutlineTarget {
    core::StageOccurrenceId occurrence;
    bool selected = false;
    bool hovered = false;
    bool read_only = false;
    std::optional<std::uint32_t> model_node = std::nullopt;
};

// Identifies the exact generation of a screen-bound World output. Offscreen
// producers and unrelated Stages must never receive editor paint.
struct EditorWorldOverlayOutput {
    RenderSurface output;
    std::vector<EditorWorldOutlineTarget> targets;
    std::optional<core::CameraMatrices> grid_camera;
    // Projected, clipped wireframes, used only when this output's mask could
    // not be completed. Keep them in the output's ordered composition.
    QuadBatch fallback;
    WorldSelectionStyle selection_style;
    std::vector<EditorWorldBoundsEdge> bounds;
    // Passive light icons use the depth-tested channel only, never the x-ray
    // bounds channel or the unoccluded fallback.
    std::vector<EditorWorldBoundsEdge> light_markers;
    std::vector<WorldMeshCommand> inspection_grids;
};
#endif

struct WorldShadowMap {
    std::size_t light_index;
    RenderSurface surface;
    core::Mat4 sampling_matrix;
    std::array<float, 4> parameters;
};

// Commands arrive in the evaluated Stage's draw order, not device sort order.
struct WorldMeshBatch {
    core::CameraMatrices camera;
    std::vector<WorldMeshCommand> commands;
    core::StageLighting lighting{};
    core::ToneMapping tone_mapping = core::ToneMapping::Aces;
    std::optional<core::StageMountKey> shadow_stage = std::nullopt;
    std::optional<core::PresentationSnapshotRevision> shadow_revision = std::nullopt;
    std::vector<WorldShadowMap> shadow_maps = {};
    float mtoon_elapsed_seconds = 0;
    std::optional<std::chrono::microseconds> mtoon_clock_epoch = std::nullopt;
    float mtoon_unscaled_elapsed_seconds = 0;
    std::optional<std::chrono::microseconds> mtoon_unscaled_clock_epoch = std::nullopt;

    float mtoon_time(const WorldMeshCommand& command) const noexcept
    {
        return command.mtoon_clock == core::LayoutClockDomain::Gameplay
                   ? mtoon_elapsed_seconds
                   : mtoon_unscaled_elapsed_seconds;
    }
    void reset_mtoon_clock() noexcept
    {
        mtoon_elapsed_seconds = mtoon_unscaled_elapsed_seconds = 0;
        mtoon_clock_epoch.reset();
        mtoon_unscaled_clock_epoch.reset();
    }
    void retain_mtoon_clock(const WorldMeshBatch& prior) noexcept
    {
        mtoon_elapsed_seconds = prior.mtoon_elapsed_seconds;
        mtoon_clock_epoch = prior.mtoon_clock_epoch;
        mtoon_unscaled_elapsed_seconds = prior.mtoon_unscaled_elapsed_seconds;
        mtoon_unscaled_clock_epoch = prior.mtoon_unscaled_clock_epoch;
    }
};

struct ShadowDepthBatch {
    core::CameraMatrices camera;
    std::vector<WorldMeshCommand> commands;
};

// Typed producer identity. The document host realizes this occurrence in an
// isolated Layout context; meshes only see the generation-checked surface.
struct LayoutSurfaceBatch {
    core::PresentationSnapshotRevision revision;
    core::StageOccurrenceId node;
    core::LayoutId layout;
    RenderSurfaceExtent extent{};
    // Revision that mounted the document, when a later revision keeps showing it.
    std::optional<core::PresentationSnapshotRevision> document_revision = std::nullopt;
};

// Authored engine-2d Materials operate in panel UV space. The resolved
// premultiplied result is then projected by the ordinary indexed World path.
struct LayoutSurfaceMaterialBatch {
    QuadBatch batch;
};

// One sampled blur radius. The reserved intermediates may be larger than this scale needs.
struct StageBlur {
    std::uint16_t scale = 1; // Raster pixels per filtered texel: 1, 2 or 4.
    Vec2 radius{};           // Texels of the producer's surface, per axis.
    // Draws the group with its Material and Color Matrix before filtering, in `viewport`.
    std::optional<QuadCommand> shade = std::nullopt;
    Rect viewport{};
};

// What an HDR resolve publishes. Anything but Final is for local inspection of one output.
// The bloom resolve shader reads the first three values.
enum class StageOutputInspection : std::uint8_t {
    Final,
    BloomThreshold, // The soft-knee extraction, per scene texel.
    Bloom,          // The filtered halo at its authored intensity.
    HdrIntensity    // Linear brightness before the curve, in false color. Editor builds only.
};

// Bloom draws one fused extraction and reduction, three reductions and three upsamples
// between the scene and its resolve. Each level is half the one before, rounded up.
inline constexpr std::uint16_t stage_bloom_levels = 4;
inline constexpr std::uint16_t stage_bloom_views = 2 * stage_bloom_levels - 1;
// Private intermediates before these hold the SDR postprocess chain.
inline constexpr std::uint16_t stage_bloom_first_intermediate = 2;

[[nodiscard]] constexpr RenderSurfaceExtent stage_bloom_level_extent(RenderSurfaceExtent extent,
                                                                     std::uint16_t level) noexcept
{
    const auto halve = [](auto axis) { return static_cast<decltype(axis)>(axis / 2 + axis % 2); };
    for (std::uint16_t i = 0; i <= level; ++i)
        extent = {halve(extent.width), halve(extent.height)};
    return extent;
}

// Opt-in cost of a camera feed or filtered group, on top of its scratch render and
// promotion. Its surfaces count against the effect working set.
struct StageSurfaceEffect {
    // Views between the scratch render and the promotion, one for every filter,
    // downsample or upsample step.
    std::uint16_t filter_views = 0;
    std::vector<RenderSurfaceExtent> intermediates = {};
    // Empty at a zero radius: the filter work is skipped but its reservation stays.
    std::optional<StageBlur> blur = std::nullopt;
    RenderSurfaceFormat scratch_format = RenderSurfaceFormat::Rgba8;
    std::vector<RenderSurfaceFormat> intermediate_formats = {};
    std::vector<QuadCommand> postprocess = {};
    core::ColorPipeline requested_pipeline = core::ColorPipeline::Sdr;
    core::ToneMapping tone_mapping = core::ToneMapping::None;
    // An HDR group stays linear for its parent instead of resolving to display color.
    bool keep_linear = false;
    // Reserved and drawn only while the output is effectively HDR.
    std::optional<core::StageBloom> bloom = std::nullopt;
    StageOutputInspection inspection = StageOutputInspection::Final;

    [[nodiscard]] std::size_t filter_count(core::ColorPipeline pipeline) const noexcept
    {
        // Only a chain following an actual HDR resolve needs a separate resolve view.
        return postprocess.empty()
                   ? filter_views
                   : postprocess.size() + (pipeline == core::ColorPipeline::Hdr ? 1u : 0u);
    }

    [[nodiscard]] std::size_t intermediate_count(core::ColorPipeline pipeline) const noexcept
    {
        return postprocess.empty() ? intermediates.size()
                                   : std::min<std::size_t>(2, filter_count(pipeline));
    }

    void reserve_postprocess(RenderSurfaceExtent extent)
    {
        filter_views = 0;
        intermediates.clear();
        if (postprocess.empty())
            return;
        filter_views = static_cast<std::uint16_t>(filter_count(requested_pipeline));
        intermediates.assign(intermediate_count(requested_pipeline), extent);
    }

    [[nodiscard]] RenderSurfaceFormat intermediate_format(std::size_t index) const noexcept
    {
        return index < intermediate_formats.size() ? intermediate_formats[index]
                                                   : RenderSurfaceFormat::Rgba8;
    }
};

struct StageSurfacePass {
    RenderSurfaceLease target;
    Rect viewport;
    std::variant<QuadBatch, WorldMeshBatch, LayoutSurfaceBatch, LayoutSurfaceMaterialBatch,
                 ShadowDepthBatch>
        content;
    // Geometry producers only. Ordinary passes leave this empty.
    std::optional<StageSurfaceEffect> effect = std::nullopt;
};

} // namespace noveltea

#endif // NOVELTEA_RENDER_STAGE_SURFACE_PASS_HPP
