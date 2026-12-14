#pragma once

#include "noveltea/renderer.hpp"
#include <set>
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
#include <array>
#include <bgfx/bgfx.h>
#endif

namespace noveltea::bgfx_backend {

class RenderHost;
class GeometrySubmission;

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

    core::Result<RenderSurfaceLease, core::Diagnostics> allocate_stage_surface(Rect,
                                                                               bool with_depth);
    core::Result<void, core::Diagnostics>
        validate_stage_surface_passes(std::span<const StageSurfacePass>) const;
    core::Result<void, core::Diagnostics> draw_stage_surface_passes(
        std::span<const StageSurfacePass>,
        const std::function<core::Result<void, core::Diagnostics>(
            const LayoutSurfaceBatch&, RenderSurfaceExtent, std::uint16_t)>& render_layout,
        bool preflight);
    [[nodiscard]] bool retained_stage_sample() const noexcept { return m_retained_stage_sample; }
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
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
    void end_frame();
    void shutdown();
    [[nodiscard]] core::Diagnostics take_diagnostics();

private:
    void touch_spatial_view(std::uint16_t view);
    core::Result<void, core::Diagnostics>
    append_shadow_passes(std::vector<StageSurfacePass>& passes, bool preflight);
    RenderHost* m_render_host;
    GeometrySubmission& m_geometry;
    const bool& m_initialized;
    const PresentationMetrics& m_presentation;
    const ShaderMaterialProject* const& m_shader_materials;
    std::uint16_t m_stage_producer_count = 0;
    std::uint16_t m_shadow_producer_count = 0;
    std::vector<RenderSurfaceLease> m_shadow_submissions;
    // Targets from the previous submitted frame may be reused, but never
    // targets referenced by a camera already queued in this GPU frame.
    std::vector<RenderSurfaceLease> m_idle_shadow_targets;
    std::set<std::string> m_shadow_warnings;
    core::Diagnostics m_shadow_diagnostics;
    struct StageSurfaceSubmission {
        RenderSurfaceLease target;
        std::uint16_t view;
        bool success = false;
    };
    std::vector<StageSurfaceSubmission> m_stage_surface_submissions;
    std::vector<RenderSurface> m_initialized_stage_surfaces;
    bool m_retained_stage_sample = false;
    struct LayoutSurfaceSubmission {
        std::uint16_t slot;
        RenderSurfaceLease target;
        core::Diagnostics errors;
    };
    std::vector<LayoutSurfaceSubmission> m_layout_surface_submissions;
    std::vector<RenderSurface> m_initialized_layout_surfaces;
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
