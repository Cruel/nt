#pragma once
#ifndef NOVELTEA_RENDERER_HPP
#define NOVELTEA_RENDERER_HPP

#include "noveltea/core/spatial_math.hpp"
#include "noveltea/core/particle_spawner.hpp"
#include "noveltea/platform.hpp"
#include "noveltea/render_diagnostics.hpp"
#include "noveltea/render/quad_batch.hpp"
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
#include "noveltea/render/editor_gizmo.hpp"
#endif
#include "noveltea/render/stage_surface_pass.hpp"
#include "noveltea/render/material.hpp"
#include "noveltea/render/rasterization_policy.hpp"
#include "noveltea/render/render_surface.hpp"
#include "noveltea/render/simulation_surface.hpp"
#include "noveltea/render/render_host_types.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/diagnostic.hpp"
#include "noveltea/render/shader.hpp"
#include "noveltea/active_text_layout.hpp"
#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/text/font.hpp"
#include "noveltea/text/text.hpp"
#include "noveltea/text/text_lab.hpp"
#include "noveltea/text/text_layout.hpp"
#include "noveltea/surface.hpp"

#include <cstddef>
#include <cstdint>
#include <array>
#include <bitset>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace noveltea {

enum class WorldCompositionPass : std::uint8_t {
    Ordinary,
    Source,
    Target,
    GameUiUnderlay,
};

enum class WorldTransitionSceneMode : std::uint8_t {
    SourceOnly,
    TargetOnly,
    Dual,
};

struct WorldTransitionSurfaceDiagnostics {
    std::uint64_t world_target_allocations = 0;
    std::uint64_t world_target_reuses = 0;
    std::uint64_t world_target_retirements = 0;
    std::uint64_t native_scene_target_allocations = 0;
    std::uint64_t native_scene_target_reuses = 0;
    std::uint64_t native_scene_target_retirements = 0;
    std::uint32_t active_world_targets = 0;
    std::uint32_t active_native_scene_targets = 0;
    std::uint32_t peak_native_scene_targets = 0;
};

struct PostprocessSurfaceDiagnostics {
    std::uint64_t allocations = 0;
    std::uint64_t reuses = 0;
    std::uint64_t retirements = 0;
    bool active = false;
};

enum class RuntimeMaterialFacet : std::uint8_t {
    OccurrenceTime,
    PaintWidth,
    PaintHeight,
    ViewportWidth,
    ViewportHeight,
    CameraZoom,
};

enum class RuntimeMaterialClock : std::uint8_t {
    Gameplay,
    UnscaledPresentation,
};

struct RuntimeMaterialUniform {
    std::string name;
    std::optional<ShaderUniformValue> value;
    std::optional<RuntimeMaterialFacet> facet;
    RuntimeMaterialClock clock = RuntimeMaterialClock::Gameplay;
    bool operator==(const RuntimeMaterialUniform&) const = default;
};

struct SimulationStepProgramRequest {
    MaterialId material;
    std::vector<MaterialUniformOverride> uniforms;
    std::vector<MaterialTextureOverride> textures;
    float delta_seconds = 0.0f;
    float time_seconds = 0.0f;
    std::uint64_t step_index = 0;
    std::uint32_t seed = 0;
    std::array<float, 32> impulse_positions{};
    std::array<float, 32> impulse_directions{};
    std::uint8_t impulse_count = 0;
    std::array<float, 4> local_pointer{};
    std::array<float, 4> local_pointer_state{};
    // Present for a `particle-process` Material.
    struct Particles {
        core::ParticleSpawnWindow window;
        std::uint32_t capacity = 1;
        core::Mat4 transform = core::identity_matrix; // Emitter to simulation space.
        float age_unit = 1;                           // Seconds per stored age unit.
    };
    std::optional<Particles> particles = std::nullopt;
};

struct RuntimePostprocessPass {
    std::string stable_identity;
    MaterialId material;
    PostprocessScope scope = PostprocessScope::World;
    std::vector<RuntimeMaterialUniform> uniforms;
    std::vector<MaterialTextureOverride> textures;
    bool operator==(const RuntimePostprocessPass&) const = default;
};

namespace bgfx_backend {
class RenderHost;
class GeometrySubmission;
class StageSurfaceExecutor;
class WorldComposition;
} // namespace bgfx_backend
class PreparedDirectCanvasBatch;
struct DirectCanvasMark {
    std::size_t quads = 0;
    std::size_t text_quads = 0;
    std::size_t grids = 0;
};
using DirectCanvasBatchLease = std::shared_ptr<const PreparedDirectCanvasBatch>;
class RetainedDirectCanvasBatch;
using RetainedDirectCanvasBatchLease = std::shared_ptr<const RetainedDirectCanvasBatch>;
using PreparedStageTextDraw = std::function<void(std::uint16_t, std::optional<RasterScissor>)>;

// Canvas producer surfaces can cover a cropped reference viewport while using
// the full retained raster allocation. Glyph phase and raster tier must use
// that pass's projection, rather than the final world raster.
struct StageTextRasterTarget {
    Rect viewport;
    RenderSurfaceExtent extent;
};

class Renderer {
public:
    Renderer();
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool initialize(const RendererConfig& config);
    void begin_frame();
    void end_frame();
    [[nodiscard]] SpatialRenderCounters spatial_render_counters() const noexcept;
    // bgfx submission identity for diagnostic frame attribution, not a GPU completion fence.
    [[nodiscard]] std::uint32_t last_submitted_bgfx_frame() const noexcept;
    // Opaque to callers. The RmlUi adapter uses it to sample leased Stage images.
    [[nodiscard]] const bgfx_backend::RenderHost& render_host() const noexcept
    {
        return *m_render_host;
    }
    void resize(const PresentationMetrics& presentation);
#if defined(NOVELTEA_PLATFORM_ANDROID)
    // Rebind a newly created Android ANativeWindow without dropping game state or GPU resources.
    [[nodiscard]] bool rebind_android_surface(void* native_window);
    [[nodiscard]] bool matches_android_surface(void* native_window) const noexcept;
#endif
    void shutdown();
    [[nodiscard]] bool request_screenshot_capture(RendererScreenshotRequest request);
    [[nodiscard]] bool can_accept_screenshot_capture() const noexcept;
    [[nodiscard]] std::optional<RendererScreenshotCapture> take_screenshot_capture();
    [[nodiscard]] bool game_viewport_capture_pending() const noexcept;
    [[nodiscard]] bool has_pending_screenshot_readback() const noexcept;
    [[nodiscard]] bool screenshot_capture_in_flight(std::uint64_t request_id) const noexcept;
    void pump_screenshot_readback_frame();
    [[nodiscard]] bool screenshot_capture_frame_active() const noexcept;
    [[nodiscard]] std::uint16_t screenshot_output_framebuffer() const noexcept;
    void finalize_screenshot_capture();

    void draw_2d(const QuadBatch& batch);
    void draw_world_2d(const QuadBatch& batch, WorldCompositionPass pass, float opacity = 1.0f);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    void draw_editor_gizmos(std::span<const EditorGizmoDraw> draws);
    void draw_editor_camera_preview(const QuadBatch& batch, Rect clip, Rect normalized_inset,
                                    Size authored_size);
    void draw_editor_camera_preview_border(Rect normalized_inset, Size authored_size);
#endif
    // All commands for an ordered Stage output share the same view. Scissor
    // is evaluated in the world raster rather than the native UI raster.
    void draw_stage_canvas(const QuadBatch& batch, Rect logical_viewport, WorldCompositionPass pass,
                           float opacity = 1.0f);
    // Admission checks every binding, then reserves actual shared-arena storage.
    // All batches of a direct render plan must be prepared together before any
    // are submitted. The prepared packets expire at end_frame().
    [[nodiscard]] core::Result<void, core::Diagnostics>
    admit_direct_canvas(std::span<const QuadBatch* const> batches, std::size_t quad_budget,
                        const QuadBatch* binding_samples = nullptr,
                        std::size_t text_quad_budget = 0,
                        std::span<const GridSize> grid_budget = {});
    [[nodiscard]] core::Result<std::vector<DirectCanvasBatchLease>, core::Diagnostics>
    prepare_direct_canvas(std::span<const QuadBatch* const> batches);
    // CPU-only, replayable sample. Resolves bindings once and pins their assets.
    [[nodiscard]] core::Result<std::vector<RetainedDirectCanvasBatchLease>, core::Diagnostics>
    retain_direct_canvas(std::span<const QuadBatch* const> batches);
    // Replays without consulting the current Material catalog. No transient
    // storage belongs to a retained packet; it is materialized per frame.
    [[nodiscard]] core::Result<std::vector<DirectCanvasBatchLease>, core::Diagnostics>
    prepare_direct_canvas(std::span<const RetainedDirectCanvasBatchLease> batches);
    // Reclaims geometry prepared since the mark. Those packets must not have been drawn.
    [[nodiscard]] DirectCanvasMark mark_direct_canvas() const noexcept;
    void rewind_direct_canvas(const DirectCanvasMark& mark) noexcept;
    void draw_direct_canvas(const PreparedDirectCanvasBatch& batch, Rect logical_viewport,
                            WorldCompositionPass pass);
    // `local_target`: the view fills its own framebuffer instead of the fitted host rectangle.
    void draw_direct_world_overlay(const PreparedDirectCanvasBatch& batch, std::uint16_t view,
                                   bool local_target);
    // Only committed demand is renewed immediately after bgfx::frame(), ahead
    // of other consumers in the next frame.
    void set_direct_canvas_next_budget(std::size_t quads, std::size_t text_quads = 0,
                                       std::vector<GridSize> grids = {}) noexcept;
    // Borrowed metrics that size Stage surfaces for a frame prepared ahead of its resize().
    // Pass null once preparation ends.
    void bind_candidate_presentation(const PresentationMetrics* presentation) noexcept;
    [[nodiscard]] core::Result<RenderSurfaceLease, core::Diagnostics>
    allocate_stage_surface(Rect logical_viewport, bool with_depth = false);
    // One named Stage output, at the size its author chose rather than a logical viewport.
    [[nodiscard]] core::Result<RenderSurfaceLease, core::Diagnostics>
    allocate_stage_output_surface(const core::StageSurfaceSize& size, bool with_depth);
    // Ephemeral RGBA8 texture for isolated Layout camera feed previews. Caller destroys the handle.
    [[nodiscard]] std::uint16_t create_preview_feed_texture(std::span<const std::uint8_t> rgba,
                                                            RenderSurfaceExtent extent);
    void destroy_preview_feed_texture(std::uint16_t handle) noexcept;
    // Linear RGBA16F storage for a flattened group of an HDR output, or RGBA8 where that is
    // unsupported. The lease records which. `size` is the named output's own size, if any.
    [[nodiscard]] core::Result<RenderSurfaceLease, core::Diagnostics>
    allocate_stage_group_surface(Rect logical_area, const core::StageSurfaceSize* size = nullptr);
    [[nodiscard]] core::Result<void, core::Diagnostics> draw_stage_surface_passes(
        std::span<const StageSurfacePass> passes,
        const std::function<core::Result<void, core::Diagnostics>(
            const LayoutSurfaceBatch&, RenderSurfaceExtent, std::uint16_t)>& render_layout = {},
        bool preflight = false);
    // Admits the complete next set of active simulations and allocates the new ones beside the
    // current set. A failure changes nothing. Slots outside the activated set are frozen.
    [[nodiscard]] core::Result<std::vector<SimulationSurfaceLease>, core::Diagnostics>
    admit_simulations(std::span<const SimulationAdmissionEntry> entries);
    void activate_simulations(std::span<const SimulationSurfaceLease> active);
    // Steps this frame's simulations in topological order, before the Stage passes that sample
    // them. `resolved` reports whether end_frame() published the result, so CPU state such as
    // clocks and input queues can advance or stay with the textures.
    [[nodiscard]] core::Result<void, core::Diagnostics>
    step_simulations(std::span<const SimulationStepRequest> requests,
                     SimulationFrameResolved resolved = {});
    // Runs deterministic steps in silent frames and publishes them. Call it between frames.
    // Returns the number of silent frames.
    [[nodiscard]] core::Result<std::uint32_t, core::Diagnostics>
    prewarm_simulations(std::span<const SimulationStepRequest> requests);
    // For a frame that fails, or replays its complete sample, outside a live Stage draw.
    void discard_simulation_frame() noexcept;
    void clear_simulation(const SimulationSurfaceLease& target) noexcept;
    [[nodiscard]] core::Result<std::uint16_t, core::Diagnostics>
    bind_simulation_step(const SimulationStepProgramRequest& request,
                         const SimulationSubstep& substep);
    [[nodiscard]] SimulationTextureBinding simulation_texture(const SimulationSurfaceLease& target,
                                                              std::uint8_t attachment);
    [[nodiscard]] SimulationDiagnostics simulation_diagnostics() const;
    void set_simulation_capability_for_test(std::optional<SimulationFloatCapability> capability);
    [[nodiscard]] bool retained_stage_sample() const noexcept;
    [[nodiscard]] core::Diagnostics take_stage_diagnostics();
    [[nodiscard]] HdrCapabilityDiagnostics hdr_capability() const;
    void set_force_hdr_unsupported_for_test(std::optional<std::string> reason);
    void set_effect_memory_limit_for_test(std::optional<std::uint64_t> limit);
    [[nodiscard]] std::span<const StageOutputColorPipelineDiagnostics>
    stage_output_color_pipeline_diagnostics() const noexcept;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    [[nodiscard]] StageOutputCost stage_output_cost(const StageSurfacePass& pass) const;
    // Draws `pass` again into a private image after its public frame has been drawn. Reuses
    // `target` when it fits. Failure leaves every public image and its diagnostics as they were.
    [[nodiscard]] core::Result<void, core::Diagnostics>
    draw_stage_output_inspection(StageSurfacePass pass, RenderSurfaceLease& target);
    // Frame-local editor requests. They do not participate in Stage admission.
    void set_editor_world_overlays(std::vector<EditorWorldOverlayOutput> outputs,
                                   std::vector<EditorGizmoDraw> overlapped_gizmos = {});
    void draw_editor_world_grid(RenderSurface output, Rect viewport, WorldCompositionPass pass);
    void draw_editor_world_outline(RenderSurface output, Rect viewport, WorldCompositionPass pass);
    void draw_editor_world_gizmo(RenderSurface output, Rect viewport, WorldCompositionPass pass);
    [[nodiscard]] std::span<const RenderSurface> editor_world_outlined_outputs() const noexcept;
#endif
    [[nodiscard]] core::Result<void, core::Diagnostics>
    validate_stage_surface_passes(std::span<const StageSurfacePass> passes) const;
    // Reserve one producer slot until the actual bgfx frame is submitted.
    // Failed scratch rendering cannot overwrite a previously admitted panel.
    [[nodiscard]] bool layout_surface_slot_queued(std::uint16_t slot) const noexcept;
    [[nodiscard]] core::Result<void, core::Diagnostics> render_layout_surface_transaction(
        const StageSurfacePass& pass, std::uint16_t slot, bool preflight,
        const std::function<core::Result<void, core::Diagnostics>(RenderSurfaceExtent,
                                                                  std::uint16_t)>& render);

    void draw_world_overlay_2d(const QuadBatch& batch, std::uint16_t view, bool local_target,
                               float opacity = 1.0f);
    void composite_ordinary_world_surface();
    void set_postprocess_material(std::optional<MaterialId> material,
                                  PostprocessScope scope = PostprocessScope::World);
    void set_runtime_postprocess_stack(std::vector<RuntimePostprocessPass> passes);
    void set_runtime_material_times(float gameplay_seconds, float unscaled_seconds,
                                    float camera_zoom) noexcept;
    [[nodiscard]] bool prepare_postprocess_surface(bool full_world_transition);
    void composite_postprocess_surface(PostprocessScope scope);
    void composite_postprocess_surface();
    void retire_postprocess_surface();
    [[nodiscard]] std::optional<PostprocessScope> active_postprocess_scope() const noexcept;
    [[nodiscard]] std::uint16_t postprocess_framebuffer() const noexcept;
    [[nodiscard]] std::uint16_t postprocess_framebuffer(PostprocessScope scope) const noexcept;
    [[nodiscard]] const PostprocessSurfaceDiagnostics&
    postprocess_surface_diagnostics() const noexcept;
    [[nodiscard]] bool prepare_world_transition_surfaces(WorldTransitionSceneMode mode);
    // Allocate and admit writable generations before a finite operation starts.
    // No render-pass declarations or GPU submissions are made by reservation.
    [[nodiscard]] bool reserve_world_transition_surfaces(WorldTransitionSceneMode mode,
                                                         const std::function<bool()>& admit);
    void retire_world_transition_surfaces();
    void composite_world_surface_to_transition_scene(WorldCompositionPass pass);
    void composite_world_transition_scene(WorldCompositionPass pass, float opacity = 1.0f);
    bool composite_world_transition_material(const MaterialId& material, float progress);
    [[nodiscard]] std::uint16_t world_transition_framebuffer(WorldCompositionPass pass) const;
    [[nodiscard]] const WorldTransitionSurfaceDiagnostics&
    world_transition_surface_diagnostics() const noexcept;
    void draw_simulation_inspection(const SimulationSurfaceLease&, std::uint8_t attachment,
                                    std::uint8_t mode, float age_unit = 1.0f);
    void draw_fullscreen_color(Color color);
    void set_shader_material_project(const ShaderMaterialProject* project);
    void set_asset_lease_lookup_scope(assets::AssetLeaseLookupScope scope) noexcept;
    void set_shader_standard_inputs(const ShaderStandardInputs& inputs);
    void set_bar_color(std::uint32_t bar_color_rgba) { m_bar_color_rgba = bar_color_rgba; }
    FontHandle load_font(const FontDesc& desc);
    TextLayout layout_text(const Text& text) const;
    TextLayout layout_text(const StyledText& text) const;
    TextLayout layout_text(const StyledText& text, float raster_scale) const;
    TextMetrics measure_text(const Text& text) const;
    void draw_text(const Text& text);
    void draw_text(const TextLayout& layout);
    void draw_text(const TextRun& run);
    void draw_active_text(const ActiveTextLayout& layout);
    [[nodiscard]] std::optional<PreparedStageTextDraw>
    prepare_stage_text_draw(const StageTextPaint& paint, bool validation_only = false,
                            bool direct_canvas = false,
                            std::optional<StageTextRasterTarget> target = std::nullopt);
    TextMetrics measure_text(FontHandle font, std::string_view text, float size) const;

    const char* renderer_name() const;
    [[nodiscard]] const RendererDeviceDiagnostics& device_diagnostics() const noexcept
    {
        return m_device_diagnostics;
    }
    const char* active_shader_variant() const;
    [[nodiscard]] const ShaderMaterialProject& builtin_hotspot_material_project() const noexcept
    {
        return m_builtin_hotspot_materials;
    }
    const char* texture_status() const { return m_texture_status.c_str(); }
    bool is_initialized() const { return m_initialized; }
    IntegerSize backbuffer_size() const { return m_backbuffer_size; }
    const PresentationMetrics& presentation() const { return m_presentation; }
    const ReferenceFrameMetrics& reference_frame() const { return m_presentation.reference; }
    const WorldRasterMetrics& world_raster() const { return m_presentation.world_raster; }
    const UiRasterMetrics& ui_raster() const { return m_presentation.ui_raster; }
    int reference_width() const { return reference_frame().size.width; }
    int reference_height() const { return reference_frame().size.height; }
    int ui_raster_width() const { return ui_raster().size.width; }
    int ui_raster_height() const { return ui_raster().size.height; }
    float reference_to_ui_raster_scale_x() const
    {
        return static_cast<float>(ui_raster_width()) / reference_width();
    }
    float reference_to_ui_raster_scale_y() const
    {
        return static_cast<float>(ui_raster_height()) / reference_height();
    }

    // Scissor/clip stack (logical coordinates; converted to framebuffer pixels internally).
    void push_scissor(int16_t x, int16_t y, uint16_t w, uint16_t h);
    void pop_scissor();

    // Reconfigure the swapchain between frames. No offscreen surfaces need resizing.
    void set_vsync(bool enabled);
    [[nodiscard]] bool vsync_enabled() const noexcept { return m_vsync; }

    // Draw developer overlay text (rendered in-viewport, not stdout).
    void debug_printf(uint16_t x, uint16_t y, uint8_t color, const char* fmt, ...);

private:
    void create_text();
    void destroy_text();
    void resize_text();
    void begin_text_frame();

    struct ScissorRect {
        int16_t x = 0, y = 0;
        uint16_t w = 0, h = 0;
        bool active = false;
    };
    ScissorRect current_scissor() const;
    RasterScissor current_ui_raster_scissor() const;
    QuadClipMap overlay_clip_map(bool local_target) const;

    const assets::AssetManager* m_assets = nullptr;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    std::uint16_t m_editor_gizmo_program = UINT16_MAX;
#endif
    const ShaderMaterialProject* m_shader_materials = nullptr;
    assets::AssetLeaseLookupScope m_asset_lease_lookup_scope =
        assets::AssetLeaseLookupScope::Runtime;
    ShaderStandardInputs m_shader_standard_inputs{};
    RendererDeviceDiagnostics m_device_diagnostics;
    bool m_initialized = false;
    bool m_vsync = true;
    PresentationMetrics m_presentation{};
    IntegerSize m_backbuffer_size{};
    std::uint32_t m_bar_color_rgba = 0x000000ff;

    // Scissor stack (logical coords, pushed at logical coords, converted on pop).
    std::vector<ScissorRect> m_scissor_stack;

    uint32_t m_default_text_font = 0;
    void* m_text_renderer = nullptr;
    ShaderMaterialProject m_builtin_hotspot_materials = make_builtin_hotspot_material_project();
    std::unique_ptr<bgfx_backend::RenderHost> m_render_host;
    std::unique_ptr<bgfx_backend::GeometrySubmission> m_geometry;
    std::unique_ptr<bgfx_backend::StageSurfaceExecutor> m_stage_surfaces;
    std::unique_ptr<bgfx_backend::WorldComposition> m_world_composition;
    std::string m_texture_status = "procedural checker";
};

} // namespace noveltea

#endif // NOVELTEA_RENDERER_HPP
