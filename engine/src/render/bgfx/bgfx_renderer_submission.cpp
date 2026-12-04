#include "noveltea/renderer.hpp"

#include "bgfx_geometry_submission.hpp"
#include "bgfx_stage_surface_executor.hpp"
#include "bgfx_world_composition.hpp"
#include "bgfx_renderer_internal.hpp"
#include "render_host.hpp"

#include <algorithm>

namespace noveltea {

using namespace bgfx_backend;

void Renderer::draw_2d(const QuadBatch& batch)
{
    if (!m_initialized || !m_geometry->ready()) {
        return;
    }

    const auto scissor =
        current_scissor().active ? std::optional{current_ui_raster_scissor()} : std::nullopt;
    m_geometry->submit_layers(batch, WorldComposition::game_layer_views(), 1.0f, scissor);
}

void Renderer::draw_world_2d(const QuadBatch& batch, WorldCompositionPass pass, float opacity)
{
    if (!m_initialized || !m_geometry->ready())
        return;
    opacity = std::clamp(opacity, 0.0f, 1.0f);
    const auto scissor =
        current_scissor().active ? std::optional{current_ui_raster_scissor()} : std::nullopt;
    m_geometry->submit_layers(batch, WorldComposition::world_layer_views(pass), opacity, scissor);
}

void Renderer::draw_world_overlay_2d(const QuadBatch& batch, std::uint16_t view, float opacity)
{
    if (!m_initialized)
        return;
    m_world_composition->configure_world_overlay(view);
    const auto scissor =
        current_scissor().active ? std::optional{current_ui_raster_scissor()} : std::nullopt;
    m_geometry->submit_ui_batch(batch, view, opacity, scissor);
}

void Renderer::draw_stage_canvas(const QuadBatch& batch, Rect viewport, WorldCompositionPass pass,
                                 float opacity)
{
    if (!m_initialized || !m_geometry->ready())
        return;
    const auto [view, scissor] = m_world_composition->canvas_placement(viewport, pass);
    if (scissor.empty())
        return;
    opacity = std::clamp(opacity, 0.0f, 1.0f);
    // Deliberately use one sequential view for all planes and viewport outputs.
    // Separate background/content views would reorder overlapping Stage outputs.
    m_geometry->submit_batch(batch, view, opacity, scissor);
}

core::Result<std::vector<RetainedDirectCanvasBatchLease>, core::Diagnostics>
Renderer::retain_direct_canvas(std::span<const QuadBatch* const> batches)
{
    return m_geometry->retain_direct_canvas(batches);
}

core::Result<std::vector<DirectCanvasBatchLease>, core::Diagnostics>
Renderer::prepare_direct_canvas(std::span<const RetainedDirectCanvasBatchLease> batches)
{
    return m_geometry->prepare_direct_canvas(batches);
}

core::Result<std::vector<DirectCanvasBatchLease>, core::Diagnostics>
Renderer::prepare_direct_canvas(std::span<const QuadBatch* const> batches)
{
    return m_geometry->prepare_direct_canvas(batches);
}

core::Result<void, core::Diagnostics>
Renderer::admit_direct_canvas(std::span<const QuadBatch* const> batches, std::size_t quad_budget,
                              const QuadBatch* binding_samples)
{
    return m_geometry->admit_direct_canvas(batches, quad_budget, binding_samples);
}

void Renderer::set_direct_canvas_next_budget(std::size_t quads) noexcept
{
    m_geometry->set_direct_canvas_next_budget(quads);
}

void Renderer::draw_direct_canvas(const PreparedDirectCanvasBatch& batch, Rect viewport,
                                  WorldCompositionPass pass)
{
    const auto [view, clip] = m_world_composition->canvas_placement(viewport, pass);
    if (!clip.empty())
        m_geometry->submit_direct_canvas(batch, view, clip);
}

void Renderer::draw_direct_world_overlay(const PreparedDirectCanvasBatch& batch, std::uint16_t view)
{
    m_world_composition->configure_world_overlay(view);
    m_geometry->submit_direct_canvas(
        batch, view,
        current_scissor().active ? std::optional{current_ui_raster_scissor()} : std::nullopt);
}

core::Result<RenderSurfaceLease, core::Diagnostics>
Renderer::allocate_stage_surface(Rect viewport, bool with_depth)
{
    return m_stage_surfaces->allocate_stage_surface(viewport, with_depth);
}

core::Result<void, core::Diagnostics>
Renderer::validate_stage_surface_passes(std::span<const StageSurfacePass> passes) const
{
    return m_stage_surfaces->validate_stage_surface_passes(passes);
}

bool Renderer::retained_stage_sample() const noexcept
{
    return m_stage_surfaces->retained_stage_sample();
}

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
void Renderer::set_editor_world_overlays(std::vector<EditorWorldOverlayOutput> outputs)
{
    m_stage_surfaces->set_editor_world_overlays(std::move(outputs));
}

void Renderer::draw_editor_world_grid(RenderSurface output, Rect viewport,
                                      WorldCompositionPass pass)
{
    const auto [view, clip] = m_world_composition->canvas_placement(viewport, pass);
    m_stage_surfaces->draw_editor_world_grid(output, viewport, view, clip);
}

void Renderer::draw_editor_world_outline(RenderSurface output, Rect viewport,
                                         WorldCompositionPass pass)
{
    const auto [view, clip] = m_world_composition->canvas_placement(viewport, pass);
    m_stage_surfaces->draw_editor_world_outline(output, viewport, view, clip);
}

std::span<const RenderSurface> Renderer::editor_world_outlined_outputs() const noexcept
{
    return m_stage_surfaces->editor_world_outlined_outputs();
}
#endif

bool Renderer::layout_surface_slot_queued(std::uint16_t slot) const noexcept
{
    return m_stage_surfaces->layout_surface_slot_queued(slot);
}

core::Result<void, core::Diagnostics> Renderer::render_layout_surface_transaction(
    const StageSurfacePass& pass, std::uint16_t slot, bool preflight,
    const std::function<core::Result<void, core::Diagnostics>(RenderSurfaceExtent, std::uint16_t)>&
        render)
{
    return m_stage_surfaces->render_layout_surface_transaction(pass, slot, preflight, render);
}

core::Result<void, core::Diagnostics> Renderer::draw_stage_surface_passes(
    std::span<const StageSurfacePass> passes,
    const std::function<core::Result<void, core::Diagnostics>(
        const LayoutSurfaceBatch&, RenderSurfaceExtent, std::uint16_t)>& render_layout,
    bool preflight)
{
    return m_stage_surfaces->draw_stage_surface_passes(passes, render_layout, preflight);
}

void Renderer::composite_ordinary_world_surface()
{
    m_world_composition->composite_ordinary_world_surface();
}

void Renderer::set_postprocess_material(std::optional<MaterialId> material, PostprocessScope scope)
{
    m_world_composition->set_postprocess_material(std::move(material), scope);
}

void Renderer::set_runtime_postprocess_stack(std::vector<RuntimePostprocessPass> passes)
{
    m_world_composition->set_runtime_postprocess_stack(std::move(passes));
}

void Renderer::set_runtime_material_times(float gameplay_seconds, float unscaled_seconds,
                                          float camera_zoom) noexcept
{
    m_world_composition->set_runtime_material_times(gameplay_seconds, unscaled_seconds,
                                                    camera_zoom);
}

bool Renderer::prepare_postprocess_surface(bool full_world_transition)
{
    return m_world_composition->prepare_postprocess_surface(full_world_transition);
}

void Renderer::composite_postprocess_surface(PostprocessScope scope)
{
    m_world_composition->composite_postprocess_surface(scope);
}

void Renderer::composite_postprocess_surface()
{
    m_world_composition->composite_postprocess_surface();
}

void Renderer::retire_postprocess_surface() { m_world_composition->retire_postprocess_surface(); }

std::optional<PostprocessScope> Renderer::active_postprocess_scope() const noexcept
{
    return m_world_composition->active_postprocess_scope();
}

std::uint16_t Renderer::postprocess_framebuffer() const noexcept
{
    return m_world_composition->postprocess_framebuffer();
}

std::uint16_t Renderer::postprocess_framebuffer(PostprocessScope scope) const noexcept
{
    return m_world_composition->postprocess_framebuffer(scope);
}

const PostprocessSurfaceDiagnostics& Renderer::postprocess_surface_diagnostics() const noexcept
{
    return m_world_composition->postprocess_surface_diagnostics();
}

bool Renderer::prepare_world_transition_surfaces(WorldTransitionSceneMode mode)
{
    return m_world_composition->prepare_world_transition_surfaces(mode);
}

bool Renderer::reserve_world_transition_surfaces(WorldTransitionSceneMode mode,
                                                 const std::function<bool()>& admit)
{
    return m_world_composition->reserve_world_transition_surfaces(mode, admit);
}

void Renderer::retire_world_transition_surfaces()
{
    m_world_composition->retire_world_transition_surfaces();
}

void Renderer::composite_world_surface_to_transition_scene(WorldCompositionPass pass)
{
    m_world_composition->composite_world_surface_to_transition_scene(pass);
}

void Renderer::composite_world_transition_scene(WorldCompositionPass pass, float opacity)
{
    m_world_composition->composite_world_transition_scene(pass, opacity);
}

std::uint16_t Renderer::world_transition_framebuffer(WorldCompositionPass pass) const
{
    return m_world_composition->world_transition_framebuffer(pass);
}

const WorldTransitionSurfaceDiagnostics&
Renderer::world_transition_surface_diagnostics() const noexcept
{
    return m_world_composition->world_transition_surface_diagnostics();
}

void Renderer::finalize_screenshot_capture()
{
    m_render_host->finalize_screenshot_capture(
        m_presentation, m_bar_color_rgba, [this](const QuadCommand& command, bgfx::ViewId view) {
            m_geometry->submit_copy_quad(command, view);
        });
}

void Renderer::draw_fullscreen_color(Color color)
{
    QuadCommand command;
    command.rect = {0.0f, 0.0f, static_cast<float>(reference_width()),
                    static_cast<float>(reference_height())};
    command.color = color;
    m_geometry->submit_fullscreen_color(command, ViewGameTransition);
}

RasterScissor Renderer::current_ui_raster_scissor() const
{
    const ScissorRect scissor = current_scissor();
    const Rect transformed{
        static_cast<float>(scissor.x) * reference_to_ui_raster_scale_x(),
        static_cast<float>(scissor.y) * reference_to_ui_raster_scale_y(),
        static_cast<float>(scissor.w) * reference_to_ui_raster_scale_x(),
        static_cast<float>(scissor.h) * reference_to_ui_raster_scale_y(),
    };
    return RasterizationPolicy::clip_scissor(
        RasterizationPolicy::contain_transformed_scissor(transformed), ui_raster_width(),
        ui_raster_height());
}

} // namespace noveltea
