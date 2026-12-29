#pragma once

#include "noveltea/renderer.hpp"
#include "render/bgfx/bgfx_material_binder.hpp"
#include <bgfx/bgfx.h>
#include <set>

namespace noveltea::bgfx_backend {

class RenderHost;
struct PreparedMaterialBindings;

// Transient geometry for a promotion; allocated before any public target is written.
struct PreparedQuadGeometry {
    bgfx::TransientVertexBuffer vertices;
    bgfx::TransientIndexBuffer indices;
};

// One explicit view per game layer; ordering and routing policy belong to composition.
struct QuadLayerViews {
    bgfx::ViewId background;
    bgfx::ViewId main;
    bgfx::ViewId foreground;
    bgfx::ViewId ui_overlay;
    [[nodiscard]] bgfx::ViewId for_layer(GameLayer layer) const noexcept;
};

struct EffectRejection {
    const char* code;
    const char* message;
};
inline constexpr EffectRejection emission_custom_fragment{
    "stage.emission_material",
    "Emission requires an engine fragment and a Mesh without a Material"};
inline constexpr EffectRejection emission_mask_missing{"stage.emission_mask_missing",
                                                       "Emission Mask image is not resident"};
inline constexpr EffectRejection effect_sampler_limit{
    "stage.effect_sampler_limit", "Quad effects require a device with 14 texture samplers"};
inline constexpr EffectRejection visual_mask_custom_fragment{
    "stage.visual_mask_custom_fragment",
    "Visual Mask cannot process a custom fragment shader. Flatten the node and mask the group."};
inline constexpr EffectRejection visual_mask_missing{"stage.visual_mask_missing",
                                                     "Visual Mask image is not resident"};
inline constexpr EffectRejection visual_mask_sampler_limit{
    "stage.visual_mask_sampler_limit", "Visual Mask requires a device with 15 texture samplers"};
inline constexpr EffectRejection deformation_custom_vertex{
    "stage.deformation_custom_vertex",
    "Deformation cannot process a custom vertex shader. Flatten the node and deform the group."};
inline constexpr EffectRejection world_deformation_custom_vertex{
    "stage.deformation_custom_vertex",
    "Deformation cannot process a custom vertex shader. Use the engine's World vertex shader."};
inline constexpr EffectRejection deformation_grid_missing{"stage.deformation_grid_missing",
                                                          "Deformation requires a grid"};
inline constexpr EffectRejection deformation_weights_missing{
    "stage.deformation_weights_missing", "Deformation influence image is not resident"};
inline constexpr EffectRejection world_sampler_limit{
    "stage.world_sampler_limit",
    "This device has fewer texture samplers than the World Material needs"};
inline constexpr EffectRejection deformation_weights_unsupported{
    "stage.deformation_weights_unsupported",
    "Weighted deformation requires 16 texture samplers and filtered RGBA8 vertex textures"};
inline constexpr EffectRejection color_matrix_custom_fragment{
    "stage.color_matrix_custom_fragment",
    "Color Matrix cannot process a custom fragment shader. Flatten the node and grade the group."};
inline constexpr EffectRejection hdr_incompatible_material{
    "stage.hdr_incompatible_material",
    "Linear HDR output requires a Material certified for sdr-and-linear-hdr."};

// Owns built-in geometry resources, ordered submission and retained direct Canvas packets.
// Pass sequencing and surface generations belong to the caller and RenderHost.
class GeometrySubmission {
public:
    GeometrySubmission(RenderHost& host, const bool& initialized,
                       const ShaderMaterialProject* const& materials,
                       const ShaderStandardInputs& inputs, const ShaderMaterialProject& hotspots)
        : m_render_host(&host), m_initialized(initialized), m_shader_materials(materials),
          m_shader_standard_inputs(inputs), m_builtin_hotspot_materials(hotspots)
    {
    }

    void initialize(const assets::AssetManager* assets, assets::AssetLeaseLookupScope scope);
    void shutdown(const assets::AssetManager* assets);
    bool ready() const noexcept;
    bool world_mesh_ready() const noexcept;
    void set_stage_text_preparer(
        std::function<std::optional<PreparedStageTextDraw>(const StageTextPaint&, bool,
                                                           std::optional<StageTextRasterTarget>)>
            prepare)
    {
        m_prepare_text = std::move(prepare);
    }
    // Admission counts World-sized vertices. Converts a Canvas grid's bytes.
    [[nodiscard]] static std::uint64_t canvas_grid_admission_vertices(std::uint32_t vertices);
    void submit_layers(const QuadBatch&, QuadLayerViews, float opacity,
                       std::optional<RasterScissor>);
    void submit_ui_batch(const QuadBatch&, std::uint16_t view, float opacity,
                         std::optional<RasterScissor> clip,
                         std::optional<QuadClipMap> clip_map = std::nullopt);
    bool submit_batch(const QuadBatch&, std::uint16_t view, float opacity,
                      std::optional<RasterScissor> clip, bool require_complete = false,
                      std::optional<StageTextRasterTarget> target = std::nullopt,
                      MaterialOutputPipeline pipeline = MaterialOutputPipeline::Sdr);
    // Screen output: subdivided quads consume the grids reserved at admission.
    void submit_screen_batch(const QuadBatch&, std::uint16_t view, float opacity,
                             std::optional<RasterScissor> clip, const QuadClipMap&);
    bool submit_material_quad(const QuadCommand&, std::uint16_t view,
                              std::optional<RasterScissor> clip);
    bool submit_premultiplied_quad(const QuadCommand&, std::uint16_t view, bool blend,
                                   std::optional<RasterScissor> clip = std::nullopt);
    void submit_copy_quad(const QuadCommand&, std::uint16_t view);
    bool submit_stage_postprocess_quad(const QuadCommand&, std::uint16_t view,
                                       bgfx::TextureHandle input);
    bool submit_postprocess_quad(const QuadCommand&, std::uint16_t view, RenderSurface input,
                                 std::optional<RenderSurface> output);
    bool submit_transition_quad(const QuadCommand&, std::uint16_t view, RenderSurface source,
                                RenderSurface target, float progress);
    void submit_simulation_inspection(const QuadCommand&, std::uint16_t view, std::uint16_t texture,
                                      std::uint16_t state1_texture, std::uint8_t mode,
                                      float age_unit = 1.0f);
    void submit_fullscreen_color(const QuadCommand&, std::uint16_t view);
    bool submit_world_mesh(std::uint16_t view, const WorldMeshCommand&, const WorldMeshBatch&,
                           bool outline, MaterialOutputPipeline output);
    // Automatic grading runs only inside an engine fragment.
    [[nodiscard]] static const EffectRejection*
    reject_quad_effects(const QuadCommand& command) noexcept;
    [[nodiscard]] static bool supports_deformation_weights(const bgfx::Caps& caps) noexcept;
    // Null when the command's deformation, if any, can be drawn.
    [[nodiscard]] const EffectRejection* reject_deformation(const QuadCommand&) const;
    // The same for a World draw. Also checks the samplers its programs declare.
    [[nodiscard]] const EffectRejection* reject_world_draw(const WorldMeshCommand&) const;
    [[nodiscard]] bool accepts_fragment_effects(const MaterialId&, bool world) const;
    [[nodiscard]] bool accepts_hdr_output(const MaterialId&) const;
    [[nodiscard]] bool ensure_hdr_resolve(bool bloom);
    bool shadow_ready() const noexcept;
    bool submit_shadow_caster(std::uint16_t view, const WorldMeshCommand&,
                              const core::CameraMatrices& light);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    [[nodiscard]] bool editor_outline_ready() const noexcept;
    bool submit_editor_inspection_grid(std::uint16_t view, const WorldMeshCommand&);
    bool submit_editor_outline_depth(std::uint16_t view, const WorldMeshCommand&);
    bool submit_editor_outline_geometry(std::uint16_t view, const WorldMeshCommand&,
                                        std::uint64_t state);
    bool submit_editor_outline_mask(std::uint16_t view, const WorldMeshCommand&,
                                    const EditorWorldOutlineTarget&, bool occluded);
    bool submit_editor_bounds(std::uint16_t view, std::span<const EditorWorldBoundsEdge> edges,
                              bool occluded);
    void submit_editor_outline_composite(std::uint16_t view, std::uint16_t texture,
                                         std::uint16_t bounds, Vec2 texel_step, Vec2 border_step,
                                         const WorldSelectionStyle& style,
                                         const PreparedQuadGeometry&, RasterScissor clip);
    void submit_editor_grid(std::uint16_t view, Rect viewport, RasterScissor clip,
                            const core::CameraMatrices& camera);
#endif
    bool bind_straight_quad(const QuadCommand&, bgfx::ProgramHandle&,
                            PreparedMaterialBindings&) const;
    bool prepare_promotion(const QuadCommand&, PreparedQuadGeometry&);
    bool bind_resident_promotion(const QuadCommand&) const;
    void submit_promotion(std::uint16_t view, std::uint16_t texture,
                          const PreparedQuadGeometry* geometry = nullptr);
    void submit_hdr_resolve(std::uint16_t view, std::uint16_t texture, core::ToneMapping curve,
                            const PreparedQuadGeometry* geometry = nullptr);
    enum class BloomStep : std::uint8_t {
        Extract,
        Down,
        // Adds to the target instead of replacing it.
        Up
    };
    bool submit_bloom_step(std::uint16_t view, std::uint16_t texture, RenderSurfaceExtent source,
                           BloomStep step, const core::StageBloom& bloom);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    [[nodiscard]] bool ensure_hdr_intensity();
    void submit_hdr_intensity(std::uint16_t view, std::uint16_t texture,
                              const PreparedQuadGeometry& geometry);
#endif
    void submit_bloom_resolve(std::uint16_t view, std::uint16_t scene, RenderSurfaceExtent extent,
                              std::uint16_t bloom_texture, core::ToneMapping curve,
                              const core::StageBloom& bloom, StageOutputInspection inspection,
                              const PreparedQuadGeometry& geometry);
    bool submit_quad(const QuadCommand&, std::uint16_t view, float opacity,
                     std::optional<RasterScissor> clip, bool require_complete, bool explicit_clip,
                     std::optional<StageTextRasterTarget> target);
    // One separable step. `values` is u_stageBlur of fs_stage_blur.sc.
    bool submit_stage_blur(std::uint16_t view, std::uint16_t texture, Rect uv,
                           const std::array<float, 12>& values);

    core::Result<void, core::Diagnostics> admit_direct_canvas(std::span<const QuadBatch* const>,
                                                              std::size_t quad_budget,
                                                              const QuadBatch* binding_samples,
                                                              std::size_t text_quad_budget,
                                                              std::span<const GridSize> grids);
    core::Result<std::vector<RetainedDirectCanvasBatchLease>, core::Diagnostics>
        retain_direct_canvas(std::span<const QuadBatch* const>);
    core::Result<std::vector<DirectCanvasBatchLease>, core::Diagnostics>
        prepare_direct_canvas(std::span<const QuadBatch* const>);
    core::Result<std::vector<DirectCanvasBatchLease>, core::Diagnostics>
        prepare_direct_canvas(std::span<const RetainedDirectCanvasBatchLease>);
    [[nodiscard]] DirectCanvasMark mark_direct_canvas() const noexcept;
    void rewind_direct_canvas(const DirectCanvasMark&) noexcept;
    void submit_direct_canvas(const PreparedDirectCanvasBatch&, std::uint16_t view,
                              std::optional<RasterScissor> clip, const QuadClipMap&);
    void set_direct_canvas_next_budget(std::size_t quads, std::size_t text_quads,
                                       std::vector<GridSize> grids) noexcept
    {
        m_direct_canvas_next_budget = quads;
        m_direct_text_next_budget = text_quads;
        m_direct_grid_next_budget = std::move(grids);
    }
    void renew_direct_canvas_reservation();
    // After silent frames, which consume the storage admitted for the picture that follows them.
    void restore_direct_canvas_reservation();
    void reset_direct_canvas();

private:
    bool set_quad_buffers(const QuadCommand&);
    template<class GetView>
    bool submit_ordered(const QuadBatch&, float opacity, GetView, std::optional<RasterScissor>,
                        bool require_complete, bool explicit_clip,
                        std::optional<StageTextRasterTarget> target = std::nullopt,
                        std::optional<QuadClipMap> clip_map = std::nullopt);
    // Binds a live mask to its texture for `view`. False when it cannot be sampled there; the
    // draw must then be dropped.
    [[nodiscard]] bool resolve_visual_mask(std::optional<VisualMaskDraw>&,
                                           std::uint16_t view) const;
    // False when the mask image is not resident; the draw must then be dropped.
    [[nodiscard]] bool set_visual_mask(const VisualMaskDraw&, Rect uv) const;
    void set_deformation(const DeformationUniform& values, bgfx::TextureHandle weights) const;
    // Binds what every deformed World vertex program reads. Never pair it with `bind_model_skin`.
    // `samples_surface` when the vertices carry surface-oriented UVs.
    [[nodiscard]] bool set_world_deformation(const WorldMeshCommand&, bool samples_surface) const;
    // `vertex` is a system program name; `fragment` a complete asset path.
    [[nodiscard]] std::uint16_t deformed_world_program(std::string_view vertex,
                                                       std::string fragment) const;
    // The same with the fragment of a system program.
    [[nodiscard]] std::uint16_t deformed_system_program(std::string_view vertex,
                                                        std::string_view fragment) const;
    // The linear-light variant of a preset highlight. An authored fragment stays as it is.
    [[nodiscard]] std::uint16_t linear_hotspot_program(const QuadCommand& highlight,
                                                       std::uint16_t program) const;
    // The same fragment stage behind the engine's displacing vertex stage.
    [[nodiscard]] std::uint16_t deformed_program(const DeformationDraw&,
                                                 ShaderProgramResolution resolution) const;
    [[nodiscard]] std::uint16_t effect_quad_program(const QuadCommand&,
                                                    std::uint16_t ordinary) const;
    void set_emission(const std::optional<EmissionDraw>& emission, Rect uv,
                      PreparedMaterialBindings* prepared = nullptr) const;
    void set_color_grade(const std::optional<core::ColorMatrix>&, bool keep_alpha,
                         bool premultiplied_source) const;
    void set_output_pipeline(
        MaterialOutputPipeline pipeline, bool linear_texture = false,
        stage_node_registry::BlendMode mode = stage_node_registry::default_blend_mode) const;
    bool submit_default_quad(const QuadCommand&, std::uint16_t view,
                             std::optional<RasterScissor> clip);
    // Resolves the draw Material of an emitter with a drawable pool. The pool textures are looked
    // up when `prepared` binds, so a packet made before this frame's steps shows their result.
    [[nodiscard]] bgfx::ProgramHandle bind_particles(const ParticleDraw&, float opacity,
                                                     stage_node_registry::BlendMode,
                                                     const std::optional<VisualMaskDraw>&,
                                                     MaterialOutputPipeline,
                                                     PreparedMaterialBindings& prepared);
    void submit_bound_particles(const PreparedMaterialBindings&, bgfx::ProgramHandle,
                                std::uint32_t capacity, std::uint16_t view,
                                std::optional<RasterScissor> clip, std::uint64_t state);
    // Succeeds without drawing when the emitter has no pool.
    bool submit_particles(const ParticleDraw&, std::uint16_t view, float opacity,
                          stage_node_registry::BlendMode, std::optional<VisualMaskDraw>,
                          MaterialOutputPipeline, std::optional<RasterScissor> clip,
                          std::uint64_t depth_state);
    // One static quad per slot, for at least `capacity` slots.
    [[nodiscard]] bool ensure_particle_quads(std::uint32_t capacity);
    bool bind_material_quad(const QuadCommand&, std::optional<std::uint16_t> view,
                            std::uint16_t& program, PreparedMaterialBindings* prepared);

    RenderHost* m_render_host;
    const assets::AssetManager* m_assets = nullptr;
    const bool& m_initialized;
    const ShaderMaterialProject* const& m_shader_materials;
    const ShaderStandardInputs& m_shader_standard_inputs;
    const ShaderMaterialProject& m_builtin_hotspot_materials;
    std::function<std::optional<PreparedStageTextDraw>(const StageTextPaint&, bool,
                                                       std::optional<StageTextRasterTarget>)>
        m_prepare_text;
    std::size_t m_direct_canvas_next_budget = 0;
    std::size_t m_direct_text_next_budget = 0;
    std::vector<GridSize> m_direct_grid_next_budget;
    // The picture admitted since the last frame, which is still to be drawn.
    struct {
        std::size_t quads = 0;
        std::size_t text_quads = 0;
        std::vector<GridSize> grids;
    } m_direct_admitted;
    bool m_reserved_grids = false;
    uint16_t m_quad_program = UINT16_MAX;
    uint16_t m_model_program = UINT16_MAX;
    uint16_t m_model_pbr_program = UINT16_MAX;
    uint16_t m_model_mtoon_program = UINT16_MAX;
    uint16_t m_mtoon_outline_program = UINT16_MAX;
    uint16_t m_model_uniform = UINT16_MAX;
    uint16_t m_world_mesh_program = UINT16_MAX;
    uint16_t m_engine_3d_unlit_program = UINT16_MAX;
    uint16_t m_shadow_opaque_program = UINT16_MAX;
    uint16_t m_shadow_mask_program = UINT16_MAX;
    std::array<uint16_t, 5> m_shadow_uniforms{UINT16_MAX, UINT16_MAX, UINT16_MAX, UINT16_MAX,
                                              UINT16_MAX};
    std::set<std::string> m_warned_shadow_vertices;
    uint16_t m_neutral_normal_texture = UINT16_MAX;
    uint16_t m_world_surface_program = UINT16_MAX;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    uint16_t m_editor_mask_program = UINT16_MAX;
    uint16_t m_editor_model_mask_program = UINT16_MAX;
    uint16_t m_editor_outline_program = UINT16_MAX;
    uint16_t m_editor_mask_uniform = UINT16_MAX;
    uint16_t m_editor_outline_uniform = UINT16_MAX;
    uint16_t m_editor_bounds_program = UINT16_MAX;
    uint16_t m_editor_bounds_sampler = UINT16_MAX;
    uint16_t m_editor_outline_colors = UINT16_MAX;
    uint16_t m_editor_grid_program = UINT16_MAX;
    uint16_t m_editor_hdr_intensity_program = UINT16_MAX;
    uint16_t m_editor_grid_rotation = UINT16_MAX;
    uint16_t m_editor_grid_camera = UINT16_MAX;
    uint16_t m_editor_grid_lens = UINT16_MAX;
#endif
    uint16_t m_video_alpha_program = UINT16_MAX;
    uint16_t m_video_alpha_sampler = UINT16_MAX;
    uint16_t m_premultiplied_quad_program = UINT16_MAX;
    uint16_t m_graded_quad_program = UINT16_MAX;
    uint16_t m_graded_world_mesh_program = UINT16_MAX;
    uint16_t m_emission_uniform = UINT16_MAX;
    uint16_t m_emission_sampler = UINT16_MAX;
    uint16_t m_color_grade_uniform = UINT16_MAX;
    uint16_t m_masked_quad_program = UINT16_MAX;
    uint16_t m_simulation_inspection_program = UINT16_MAX;
    uint16_t m_simulation_inspection_uniform = UINT16_MAX;
    uint16_t m_simulation_inspection_state1_sampler = UINT16_MAX;
    uint16_t m_stage_blur_program = UINT16_MAX;
    uint16_t m_stage_blur_uniform = UINT16_MAX;
    uint16_t m_hdr_resolve_program = UINT16_MAX;
    uint16_t m_hdr_resolve_uniform = UINT16_MAX;
    uint16_t m_bloom_extract_program = UINT16_MAX;
    uint16_t m_bloom_down_program = UINT16_MAX;
    uint16_t m_bloom_up_program = UINT16_MAX;
    uint16_t m_bloom_resolve_program = UINT16_MAX;
    uint16_t m_bloom_uniform = UINT16_MAX;
    uint16_t m_bloom_sampler = UINT16_MAX;
    uint16_t m_output_pipeline_uniform = UINT16_MAX;
    MaterialOutputPipeline m_active_output_pipeline = MaterialOutputPipeline::Sdr;
    uint16_t m_masked_world_mesh_program = UINT16_MAX;
    uint16_t m_visual_mask_uniform = UINT16_MAX;
    uint16_t m_visual_mask_sampler = UINT16_MAX;
    uint16_t m_deformation_uniform = UINT16_MAX;
    uint16_t m_deformation_sampler = UINT16_MAX;
    uint16_t m_deformation_grid_uniform = UINT16_MAX;
    uint16_t m_hotspot_alpha_program = UINT16_MAX;
    uint16_t m_hotspot_custom_program = UINT16_MAX;
    uint16_t m_particle_vertices = UINT16_MAX;
    uint16_t m_particle_indices = UINT16_MAX;
    std::uint32_t m_particle_quads = 0;
    uint16_t m_checker_texture = UINT16_MAX;
    uint16_t m_white_texture = UINT16_MAX;
    uint16_t m_sampler = UINT16_MAX;
};

} // namespace noveltea::bgfx_backend
