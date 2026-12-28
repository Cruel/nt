#pragma once

#include "noveltea/render/simulation_surface.hpp"
#include "noveltea/renderer.hpp"
#include "render/bgfx/render_surface_pool.hpp"
#include "render/bgfx/stage_producer_schedule.hpp"
#include <set>
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
#include <array>
#include <bgfx/bgfx.h>
#endif

namespace noveltea::bgfx_backend {

class RenderHost;
class GeometrySubmission;
struct PreparedQuadGeometry;

// Owns producer slots, queued generation leases and retained-image transactions.
// The RenderHost remains the only owner of GPU surfaces and frame pass declarations.
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
void submit_editor_gizmo_meshes(RenderHost& render_host, bgfx::ViewId view,
                                bgfx::ProgramHandle program, const bgfx::VertexLayout& layout,
                                const EditorGizmoDraw& draw, bool foremost, const core::Mat4& model,
                                std::span<const std::array<std::uint16_t, 4>> scissors = {});
#endif

class StageSurfaceExecutor {
public:
    StageSurfaceExecutor(RenderHost& host, GeometrySubmission& geometry, const bool& initialized,
                         const PresentationMetrics& presentation,
                         const ShaderMaterialProject* const& materials)
        : m_render_host(&host), m_geometry(geometry), m_initialized(initialized),
          m_presentation(presentation), m_shader_materials(materials)
    {
    }

    void bind_candidate_presentation(const PresentationMetrics* presentation) noexcept
    {
        m_candidate_presentation = presentation;
    }
    core::Result<RenderSurfaceLease, core::Diagnostics>
    allocate_stage_surface(Rect, bool with_depth,
                           RenderSurfaceFormat format = RenderSurfaceFormat::Rgba8);
    core::Result<RenderSurfaceLease, core::Diagnostics>
    allocate_stage_output_surface(const core::StageSurfaceSize& size, bool with_depth,
                                  RenderSurfaceFormat format = RenderSurfaceFormat::Rgba8);
    core::Result<void, core::Diagnostics>
        validate_stage_surface_passes(std::span<const StageSurfacePass>) const;
    core::Result<void, core::Diagnostics> draw_stage_surface_passes(
        std::span<const StageSurfacePass>,
        const std::function<core::Result<void, core::Diagnostics>(
            const LayoutSurfaceBatch&, RenderSurfaceExtent, std::uint16_t)>& render_layout,
        bool preflight);
    [[nodiscard]] bool retained_stage_sample() const noexcept { return m_retained_stage_sample; }
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    [[nodiscard]] static StageOutputCost
    stage_output_cost(const StageSurfacePass& pass, const HdrCapabilityDiagnostics& capability,
                      bool depth);
    core::Result<void, core::Diagnostics> draw_stage_output_inspection(StageSurfacePass pass,
                                                                       RenderSurfaceLease& target);
    void set_editor_world_overlays(std::vector<EditorWorldOverlayOutput> outputs,
                                   std::vector<EditorGizmoDraw> overlapped_gizmos = {},
                                   std::uint16_t gizmo_program = UINT16_MAX);
    void draw_editor_world_grid(RenderSurface output, Rect viewport, std::uint16_t view,
                                RasterScissor clip);
    void draw_editor_world_outline(RenderSurface output, Rect viewport, std::uint16_t view,
                                   RasterScissor clip);
    void draw_editor_world_gizmo(RenderSurface output, Rect viewport, std::uint16_t view,
                                 RasterScissor clip);
    [[nodiscard]] bool has_editor_world_gizmo(RenderSurface output) const noexcept;
    [[nodiscard]] std::span<const RenderSurface> editor_world_outlined_outputs() const noexcept
    {
        return m_editor_outlined_outputs;
    }
#endif
    [[nodiscard]] bool layout_surface_slot_queued(std::uint16_t slot) const noexcept;
    core::Result<void, core::Diagnostics> render_layout_surface_transaction(
        const StageSurfacePass&, std::uint16_t slot, bool preflight,
        const std::function<core::Result<void, core::Diagnostics>(RenderSurfaceExtent,
                                                                  std::uint16_t)>& render);
    // Admits the complete next active set. New slots are allocated beside every retained one, so
    // a failure leaves live state untouched. The current set keeps running until activation.
    core::Result<std::vector<SimulationSurfaceLease>, core::Diagnostics>
    admit_simulations(std::span<const SimulationAdmissionEntry> entries);
    void activate_simulations(std::span<const SimulationSurfaceLease> active);
    // Requests run in the given order, which must be topological. Any failure discards the
    // simulation state of the whole frame.
    core::Result<void, core::Diagnostics>
    step_simulations(std::span<const SimulationStepRequest> requests,
                     SimulationFrameResolved resolved);
    // Returns the number of silent frames used. Publishes only if every step was submitted.
    core::Result<std::uint32_t, core::Diagnostics>
    prewarm_simulations(std::span<const SimulationStepRequest> requests);
    [[nodiscard]] SimulationTextureBinding simulation_texture(const SimulationSurfaceLease& target,
                                                              std::uint8_t attachment);
    // A frame publishes its simulation only after a complete live Stage draw and no failure.
    void record_live_stage_result(bool complete) noexcept;
    void end_frame();
    void shutdown();
    [[nodiscard]] core::Diagnostics take_diagnostics();
    [[nodiscard]] std::span<const StageOutputColorPipelineDiagnostics>
    color_pipeline_diagnostics() const noexcept
    {
        return m_color_pipeline_diagnostics;
    }

private:
    // One graph's reservations. Nothing takes effect until the whole graph is admitted.
    struct SurfacePlan {
        std::vector<RenderPassDeclaration> declarations;
        // Set only for passes that need a fresh Stage draw.
        std::vector<std::optional<StageProducerInterval>> fresh;
        StageProducerLedger producers;
        std::uint16_t shadow_producers = 0;
        EffectWorkingSet effects;
        std::vector<EffectSurfaceAllocation> frame_effects;
        // A pass reuses the retained image of a producer that already failed this frame.
        bool retained_sample = false;
    };
    enum class PlanScope : std::uint8_t {
        // A whole frame that draws every pass, such as both transition endpoints.
        Frame,
        // The current GPU frame, on top of what it has already submitted.
        Preflight,
        Live
    };
    struct EffectivePipeline {
        core::ColorPipeline requested = core::ColorPipeline::Sdr;
        core::ColorPipeline effective = core::ColorPipeline::Sdr;
        std::string fallback_reason;

        // Every color target of a pass that fell back to SDR is RGBA8.
        [[nodiscard]] RenderSurfaceFormat storage(RenderSurfaceFormat reserved) const noexcept
        {
            return requested == effective ? reserved : RenderSurfaceFormat::Rgba8;
        }
    };
    [[nodiscard]] EffectivePipeline resolve_effective_pipeline(const StageSurfacePass& pass,
                                                               bool record_diagnostics);
    [[nodiscard]] EffectivePipeline probe_effective_pipeline(const StageSurfacePass& pass) const;
    [[nodiscard]] static EffectivePipeline
    effective_pipeline_for(const StageSurfacePass& pass,
                           const HdrCapabilityDiagnostics& capability);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    validate_hdr_materials(std::span<const StageSurfacePass> passes) const;
    // Every private target the producer in `scratch_slot` draws through.
    [[nodiscard]] static std::vector<EffectSurfaceAllocation>
    producer_allocations(const StageSurfacePass& pass, const EffectivePipeline& pipeline,
                         std::uint16_t scratch_slot);
    core::Result<SurfacePlan, core::Diagnostics>
    plan_surfaces(std::span<const StageSurfacePass> passes, PlanScope scope) const;
    [[nodiscard]] bool surface_initialized(RenderSurface surface) const noexcept;
    void touch_spatial_view(std::uint16_t view);
    struct FilteredImage {
        std::uint16_t texture;
        Rect uv; // Top-left origin.
    };
    // Bloom of this pass, or null when it has none or fell back to SDR.
    [[nodiscard]] static const core::StageBloom* active_bloom(const StageSurfacePass& pass,
                                                              bool effective_hdr) noexcept;
    // Queues the seven bloom views from `first_view` and returns the accumulated largest level.
    core::DiagnosticResult<std::uint16_t>
    bloom_stage_surface(const core::StageBloom& bloom, std::uint16_t scratch_slot,
                        std::uint16_t first_view, std::uint16_t scene, RenderSurfaceExtent extent);
    // Resolves linear HDR to premultiplied SDR. `bloom_texture` is UINT16_MAX without bloom.
    void submit_resolve(std::uint16_t view, std::uint16_t scene, std::uint16_t bloom_texture,
                        RenderSurfaceExtent extent, const StageSurfaceEffect& effect,
                        const PreparedQuadGeometry& geometry);
    // Queues every filter step between the scratch render and the promotion. The Material step
    // and the vertical step share the first intermediate; no step samples its own target.
    core::DiagnosticResult<FilteredImage>
    filter_stage_surface(const StageSurfaceEffect& effect, std::uint16_t scratch_slot,
                         std::uint16_t first_view, std::uint16_t scratch,
                         std::uint16_t bloom_texture, RenderSurfaceExtent extent,
                         const EffectivePipeline& pipeline);
    core::Result<RenderSurfaceLease, core::Diagnostics>
    lease_stage_surface(RenderSurfaceExtent extent, bool with_depth, std::uint64_t output_bytes,
                        RenderSurfaceFormat format);
    [[nodiscard]] RenderSurfaceFormat storable_format(RenderSurfaceFormat format) const;
    core::Result<void, core::Diagnostics>
    append_shadow_passes(std::vector<StageSurfacePass>& passes, bool preflight);
    void warn_once(std::string code, std::string message);
    void retire_simulation_charges(EffectWorkingSet& effects) const;
    // Counts the views a batch needs, after checking every request in it.
    core::Result<std::uint32_t, core::Diagnostics>
    check_simulation_steps(std::span<const SimulationStepRequest> requests, bool prewarm) const;
    core::Result<void, core::Diagnostics>
    submit_simulation_substep(const SimulationStepRequest& request, std::uint16_t index,
                              std::uint16_t view);
    void resolve_simulation_frame(bool submitted);
    RenderHost* m_render_host;
    GeometrySubmission& m_geometry;
    const bool& m_initialized;
    const PresentationMetrics& m_presentation;
    const PresentationMetrics* m_candidate_presentation = nullptr;
    const ShaderMaterialProject* const& m_shader_materials;
    StageProducerLedger m_stage_producers;
    std::uint16_t m_shadow_producer_count = 0;
    std::vector<RenderSurfaceLease> m_shadow_submissions;
    // Targets from the previous submitted frame may be reused, but never
    // targets referenced by a camera already queued in this GPU frame.
    std::vector<RenderSurfaceLease> m_idle_shadow_targets;
    std::set<std::string> m_warnings;
    core::Diagnostics m_diagnostics;
    std::set<std::string> m_hdr_fallback_reasons;
    std::vector<StageOutputColorPipelineDiagnostics> m_color_pipeline_diagnostics;
    struct StageSurfaceSubmission {
        RenderSurfaceLease target;
        StageProducerInterval interval;
        bool success = false;
    };
    std::vector<StageSurfaceSubmission> m_stage_surface_submissions;
    std::vector<RenderSurface> m_initialized_stage_surfaces;
    bool m_retained_stage_sample = false;
    bool m_simulation_stage_complete = false;
    std::vector<SimulationFrameResolved> m_simulation_resolved;
    // Every effect allocation that exists now, and the ones the current frame uses.
    EffectWorkingSet m_effect_memory;
    std::vector<EffectSurfaceAllocation> m_frame_effects;
    struct LayoutSurfaceSubmission {
        std::uint16_t slot;
        RenderSurfaceLease target;
        core::Diagnostics errors;
    };
    std::vector<LayoutSurfaceSubmission> m_layout_surface_submissions;
    std::vector<RenderSurface> m_initialized_layout_surfaces;
    // Shared with lease deleters, which can outlive this executor.
    std::shared_ptr<std::uint64_t> m_output_surface_bytes = std::make_shared<std::uint64_t>(0);
    std::shared_ptr<int> m_surface_lifetime;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    struct EditorMask {
        RenderSurface output;
        RenderSurface color;
        RenderSurfaceExtent extent;
        bool complete;
    };
    struct EditorGizmoSurface {
        RenderSurface output;
        RenderSurface surface;
    };
    std::vector<EditorWorldOverlayOutput> m_editor_overlays;
    std::vector<EditorGizmoDraw> m_editor_overlapped_gizmos;
    std::uint16_t m_editor_gizmo_program = UINT16_MAX;
    // Shadow maps of each World output drawn this frame, for its inspection.
    std::vector<std::pair<RenderSurface, std::vector<WorldShadowMap>>> m_frame_shadow_maps;
    std::vector<EditorMask> m_editor_masks;
    std::vector<EditorGizmoSurface> m_editor_gizmo_surfaces;
    std::vector<RenderSurface> m_editor_outlined_outputs;
    void submit_editor_masks(std::span<const StageSurfacePass> passes,
                             std::span<const std::optional<std::size_t>> submissions);
    void submit_editor_gizmo_surfaces(std::span<const StageSurfacePass> passes,
                                      std::span<const std::optional<std::size_t>> submissions);
    void release_editor_masks();
#endif
};

} // namespace noveltea::bgfx_backend
