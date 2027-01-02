#include "noveltea/renderer.hpp"

#include "bgfx_geometry_submission.hpp"
#include "bgfx_stage_surface_executor.hpp"
#include "bgfx_world_composition.hpp"
#include "bgfx_renderer_internal.hpp"
#include "render_host.hpp"

#include <algorithm>
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
#include "bgfx_shader_loader.hpp"
#include <cmath>
#include <cstring>
#endif

namespace noveltea {

using namespace bgfx_backend;

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
void Renderer::draw_editor_gizmos(std::span<const EditorGizmoDraw> draws)
{
    if (!m_initialized || !m_assets || draws.empty())
        return;
    if (!bgfx::isValid(bgfx::ProgramHandle{m_editor_gizmo_program})) {
        const BgfxShaderLoader loader(*m_assets);
        m_editor_gizmo_program =
            loader
                .load_resolved_program("system:/editor-viewport/shaders/bgfx/" +
                                       std::string(loader.shader_variant()) + "/editor_gizmo")
                .idx;
    }
    const bgfx::ProgramHandle program{m_editor_gizmo_program};
    if (!bgfx::isValid(program))
        return;
    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Normal, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Float)
        .end();
    const bool capture = m_render_host->screenshot_capture_frame_active();
    const auto extent = m_render_host->screenshot_scene_extent();
    const auto& fitted = m_presentation.viewport.host_framebuffer_rect;
    const auto width = capture ? extent.width : fitted.width;
    const auto height = capture ? extent.height : fitted.height;
    const float sx = static_cast<float>(width) / reference_width();
    const float sy = static_cast<float>(height) / reference_height();
    const auto target =
        capture ? std::optional{m_render_host->screenshot_scene_surface()} : std::nullopt;
    if (width <= 0 || height <= 0 || reference_width() <= 0 || reference_height() <= 0)
        return;
    // Visible output rectangles are disjoint after clipping. Place each
    // camera's canonical clip coordinates into a common fitted viewport.
    // This needs only two depth clears (regular and foremost), independent
    // of the number of Stage outputs, and allocates no extra surfaces.
    for (bool foremost : {false, true}) {
        const auto view = foremost ? ViewEditorGizmoForemost : ViewEditorGizmoBegin;
        if (!m_render_host->pass(view).set_target(target))
            continue;
        bgfx::setViewRect(view, static_cast<std::uint16_t>(capture ? 0 : fitted.x),
                          static_cast<std::uint16_t>(capture ? 0 : fitted.y),
                          static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height));
        bgfx::setViewClear(view, BGFX_CLEAR_DEPTH, 0, 1.f, 0);
        bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
        m_render_host->pass(view).set_camera({core::identity_matrix, core::identity_matrix});
        for (const auto& draw : draws) {
            if (draw.overlapped_world_surface &&
                m_stage_surfaces->has_editor_world_gizmo(*draw.overlapped_world_surface))
                continue;
            const auto left = std::clamp(static_cast<int>(std::floor(draw.viewport.x * sx)), 0,
                                         static_cast<int>(width));
            const auto top = std::clamp(static_cast<int>(std::floor(draw.viewport.y * sy)), 0,
                                        static_cast<int>(height));
            const auto right = std::clamp(
                static_cast<int>(std::ceil((draw.viewport.x + draw.viewport.width) * sx)), 0,
                static_cast<int>(width));
            const auto bottom = std::clamp(
                static_cast<int>(std::ceil((draw.viewport.y + draw.viewport.height) * sy)), 0,
                static_cast<int>(height));
            if (left >= right || top >= bottom)
                continue;
            auto placement = core::identity_matrix;
            placement[0] = draw.viewport.width / reference_width();
            placement[5] = draw.viewport.height / reference_height();
            placement[12] =
                2 * (draw.viewport.x + draw.viewport.width * .5f) / reference_width() - 1;
            placement[13] =
                1 - 2 * (draw.viewport.y + draw.viewport.height * .5f) / reference_height();
            const auto model =
                core::multiply(placement, core::multiply(draw.camera.projection, draw.camera.view));
            std::vector<std::array<std::uint16_t, 4>> scissors;
            scissors.reserve(draw.clips.size());
            for (const auto& clip : draw.clips) {
                const auto l = std::clamp(static_cast<int>(std::ceil(clip.x * sx)), left, right);
                const auto t = std::clamp(static_cast<int>(std::ceil(clip.y * sy)), top, bottom);
                const auto r = std::clamp(static_cast<int>(std::floor((clip.x + clip.width) * sx)),
                                          left, right);
                const auto b = std::clamp(static_cast<int>(std::floor((clip.y + clip.height) * sy)),
                                          top, bottom);
                if (l < r && t < b)
                    scissors.push_back({static_cast<std::uint16_t>(l + (capture ? 0 : fitted.x)),
                                        static_cast<std::uint16_t>(t + (capture ? 0 : fitted.y)),
                                        static_cast<std::uint16_t>(r - l),
                                        static_cast<std::uint16_t>(b - t)});
            }
            if (!scissors.empty())
                submit_editor_gizmo_meshes(*m_render_host, view, program, layout, draw, foremost,
                                           model, scissors);
        }
    }
}
namespace {
IntegerRect camera_preview_framebuffer_rect(const IntegerRect& fb, Rect inset)
{
    if (fb.width <= 0 || fb.height <= 0)
        return {0, 0, 0, 0};
    const int left = std::clamp(static_cast<int>(std::round(inset.x * fb.width)), 0, fb.width - 1);
    const int top = std::clamp(static_cast<int>(std::round(inset.y * fb.height)), 0, fb.height - 1);
    const int right = std::clamp(static_cast<int>(std::round((inset.x + inset.width) * fb.width)),
                                 left + 1, fb.width);
    const int bottom = std::clamp(
        static_cast<int>(std::round((inset.y + inset.height) * fb.height)), top + 1, fb.height);
    return {fb.x + left, fb.y + top, right - left, bottom - top};
}
} // namespace

void Renderer::draw_editor_camera_preview(const QuadBatch& batch, Rect clip, Rect inset,
                                          Size authored)
{
    if (!m_initialized || !m_geometry->ready() || m_render_host->screenshot_capture_frame_active())
        return;
    const auto rect =
        camera_preview_framebuffer_rect(m_presentation.viewport.host_framebuffer_rect, inset);
    const auto [x, y, w, h] = rect;
    if (w <= 0 || h <= 0)
        return;
    const auto view = ViewEditorCameraPreview;
    if (!m_render_host->pass(view).set_target(std::nullopt))
        return;
    bgfx::setViewRect(view, x, y, w, h);
    bgfx::setViewClear(view, BGFX_CLEAR_NONE);
    bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
    auto ortho = core::identity_matrix;
    ortho[0] = 2 / authored.width;
    ortho[5] = -2 / authored.height;
    ortho[12] = -1;
    ortho[13] = 1;
    bgfx::setViewTransform(view, nullptr, ortho.data());
    auto scissor = RasterizationPolicy::clip_scissor(
        RasterizationPolicy::contain_transformed_scissor(
            {clip.x * w / authored.width, clip.y * h / authored.height,
             clip.width * w / authored.width, clip.height * h / authored.height}),
        w, h);
    if (scissor.empty())
        return;
    scissor.x += x;
    scissor.y += y;
    m_geometry->submit_batch(batch, view, 1.f, scissor);
}

void Renderer::draw_editor_camera_preview_border(Rect inset, Size authored)
{
    const auto rect =
        camera_preview_framebuffer_rect(m_presentation.viewport.host_framebuffer_rect, inset);
    if (rect.width <= 0 || rect.height <= 0 || authored.width <= 0 || authored.height <= 0)
        return;
    // A one-logical-pixel stroke, drawn entirely inside the same snapped
    // framebuffer rectangle as the image. No independently composited DOM.
    const auto& logical = m_presentation.viewport.host_logical_rect;
    const auto& framebuffer = m_presentation.viewport.host_framebuffer_rect;
    const float tx = authored.width / rect.width *
                     std::clamp(std::round(float(framebuffer.width) / std::max(1, logical.width)),
                                1.f, float(rect.width));
    const float ty = authored.height / rect.height *
                     std::clamp(std::round(float(framebuffer.height) / std::max(1, logical.height)),
                                1.f, float(rect.height));
    const Color color{1.f, 1.f, 1.f, .4f};
    QuadBatch border;
    border.draw_colored_quad({0, 0, authored.width, ty}, color);
    if (authored.height > ty)
        border.draw_colored_quad({0, authored.height - ty, authored.width, ty}, color);
    if (authored.height > 2 * ty) {
        border.draw_colored_quad({0, ty, tx, authored.height - 2 * ty}, color);
        if (authored.width > tx)
            border.draw_colored_quad({authored.width - tx, ty, tx, authored.height - 2 * ty},
                                     color);
    }
    draw_editor_camera_preview(border, {0, 0, authored.width, authored.height}, inset, authored);
}
#endif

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

QuadClipMap Renderer::overlay_clip_map(bool local_target) const
{
    const auto& host = m_presentation.viewport.host_framebuffer_rect;
    return {{reference_to_ui_raster_scale_x(), reference_to_ui_raster_scale_y()},
            local_target ? Vec2{} : Vec2{static_cast<float>(host.x), static_cast<float>(host.y)}};
}

void Renderer::draw_world_overlay_2d(const QuadBatch& batch, std::uint16_t view, bool local_target,
                                     float opacity)
{
    if (!m_initialized)
        return;
    m_world_composition->configure_world_overlay(view);
    const auto scissor =
        current_scissor().active ? std::optional{current_ui_raster_scissor()} : std::nullopt;
    m_geometry->submit_ui_batch(batch, view, opacity, scissor, overlay_clip_map(local_target));
}

void Renderer::draw_stage_canvas(const QuadBatch& batch, Rect viewport, WorldCompositionPass pass,
                                 float opacity)
{
    if (!m_initialized || !m_geometry->ready())
        return;
    const auto [view, scissor, map] = m_world_composition->canvas_placement(viewport, pass);
    if (scissor.empty())
        return;
    opacity = std::clamp(opacity, 0.0f, 1.0f);
    // Deliberately use one sequential view for all planes and viewport outputs.
    // Separate background/content views would reorder overlapping Stage outputs.
    m_geometry->submit_screen_batch(batch, view, opacity, scissor, map);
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
                              const QuadBatch* binding_samples, std::size_t text_quad_budget,
                              std::span<const GridSize> grid_budget)
{
    return m_geometry->admit_direct_canvas(batches, quad_budget, binding_samples, text_quad_budget,
                                           grid_budget);
}

void Renderer::set_direct_canvas_next_budget(std::size_t quads, std::size_t text_quads,
                                             std::vector<GridSize> grids) noexcept
{
    m_geometry->set_direct_canvas_next_budget(quads, text_quads, std::move(grids));
}

DirectCanvasMark Renderer::mark_direct_canvas() const noexcept
{
    return m_geometry->mark_direct_canvas();
}

void Renderer::rewind_direct_canvas(const DirectCanvasMark& mark) noexcept
{
    m_geometry->rewind_direct_canvas(mark);
}

void Renderer::draw_direct_canvas(const PreparedDirectCanvasBatch& batch, Rect viewport,
                                  WorldCompositionPass pass)
{
    const auto [view, clip, map] = m_world_composition->canvas_placement(viewport, pass);
    if (!clip.empty())
        m_geometry->submit_direct_canvas(batch, view, clip, map);
}

void Renderer::draw_direct_world_overlay(const PreparedDirectCanvasBatch& batch, std::uint16_t view,
                                         bool local_target)
{
    m_world_composition->configure_world_overlay(view);
    m_geometry->submit_direct_canvas(
        batch, view,
        current_scissor().active ? std::optional{current_ui_raster_scissor()} : std::nullopt,
        overlay_clip_map(local_target));
}

void Renderer::bind_candidate_presentation(const PresentationMetrics* presentation) noexcept
{
    m_stage_surfaces->bind_candidate_presentation(presentation);
}

core::Result<RenderSurfaceLease, core::Diagnostics>
Renderer::allocate_stage_surface(Rect viewport, bool with_depth)
{
    return m_stage_surfaces->allocate_stage_surface(viewport, with_depth);
}

core::Result<RenderSurfaceLease, core::Diagnostics>
Renderer::allocate_stage_output_surface(const core::StageSurfaceSize& size, bool with_depth)
{
    return m_stage_surfaces->allocate_stage_output_surface(size, with_depth);
}

std::uint16_t Renderer::create_preview_feed_texture(std::span<const std::uint8_t> rgba,
                                                    RenderSurfaceExtent extent)
{
    if (!m_initialized || extent.width == 0 || extent.height == 0 || extent.width > 4096 ||
        extent.height > 4096)
        return UINT16_MAX;
    const std::size_t expected =
        static_cast<std::size_t>(extent.width) * static_cast<std::size_t>(extent.height) * 4u;
    if (rgba.size() != expected)
        return UINT16_MAX;
    const auto* memory = bgfx::copy(rgba.data(), static_cast<std::uint32_t>(rgba.size()));
    const auto handle =
        bgfx::createTexture2D(extent.width, extent.height, false, 1, bgfx::TextureFormat::RGBA8,
                              BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP, memory);
    return bgfx::isValid(handle) ? handle.idx : UINT16_MAX;
}

void Renderer::destroy_preview_feed_texture(std::uint16_t handle) noexcept
{
    if (handle == UINT16_MAX || !m_initialized)
        return;
    const bgfx::TextureHandle texture{handle};
    if (bgfx::isValid(texture))
        bgfx::destroy(texture);
}

core::Result<RenderSurfaceLease, core::Diagnostics>
Renderer::allocate_stage_group_surface(Rect area, const core::StageSurfaceSize* size)
{
    constexpr auto format = RenderSurfaceFormat::Rgba16f;
    return size ? m_stage_surfaces->allocate_stage_output_surface(*size, false, format)
                : m_stage_surfaces->allocate_stage_surface(area, false, format);
}

core::Result<void, core::Diagnostics>
Renderer::validate_stage_surface_passes(std::span<const StageSurfacePass> passes) const
{
    return m_stage_surfaces->validate_stage_surface_passes(passes);
}

core::Result<std::vector<SimulationSurfaceLease>, core::Diagnostics>
Renderer::admit_simulations(std::span<const SimulationAdmissionEntry> entries)
{
    return m_stage_surfaces->admit_simulations(entries);
}

void Renderer::activate_simulations(std::span<const SimulationSurfaceLease> active)
{
    m_stage_surfaces->activate_simulations(active);
}

core::Result<void, core::Diagnostics>
Renderer::step_simulations(std::span<const SimulationStepRequest> requests,
                           SimulationFrameResolved resolved)
{
    return m_stage_surfaces->step_simulations(requests, std::move(resolved));
}

core::Result<std::uint32_t, core::Diagnostics>
Renderer::prewarm_simulations(std::span<const SimulationStepRequest> requests)
{
    return m_stage_surfaces->prewarm_simulations(requests);
}

void Renderer::discard_simulation_frame() noexcept
{
    m_stage_surfaces->record_live_stage_result(false);
}

void Renderer::clear_simulation(const SimulationSurfaceLease& target) noexcept
{
    if (m_render_host && target)
        m_render_host->simulations.clear(target->surface);
}

core::Result<std::uint16_t, core::Diagnostics>
Renderer::bind_simulation_step(const SimulationStepProgramRequest& request,
                               const SimulationSubstep& substep)
{
    using Result = core::Result<std::uint16_t, core::Diagnostics>;
    if (!m_render_host || !m_render_host->material_binder || !m_shader_materials)
        return Result::failure({{.code = "stage.simulation_program_unavailable",
                                 .message = "Simulation Material binder is unavailable"}});
    const float width = static_cast<float>(substep.extent.width);
    const float height = static_cast<float>(substep.extent.height);
    SimulationMaterialInputs inputs{
        .delta_seconds = request.delta_seconds,
        .resolution = {width, height, width > 0.f ? 1.f / width : 0.f,
                       height > 0.f ? 1.f / height : 0.f},
        .params = {request.time_seconds, static_cast<float>(request.step_index),
                   static_cast<float>(request.seed), 0.f},
        .impulse_positions = request.impulse_positions,
        .impulse_directions = request.impulse_directions,
        .impulse_count = request.impulse_count,
    };
    for (std::size_t i = 0; i < substep.state.size() && i < inputs.previous_state.size(); ++i)
        inputs.previous_state[i] = bgfx::TextureHandle{substep.state[i]};
    ParticleProcessMaterialInputs particles;
    if (request.particles) {
        const auto& window = request.particles->window;
        // The shader reads the seed modulo 2^24, and a float holds no larger integer exactly.
        inputs.params[2] = static_cast<float>((request.seed ^ (request.seed >> 24)) & 0xffffffu);
        inputs.params[3] = request.particles->age_unit;
        particles = {.simulation = inputs,
                     .spawn_window = {static_cast<float>(window.first),
                                      static_cast<float>(window.count),
                                      static_cast<float>(request.particles->capacity),
                                      static_cast<float>(window.salt)},
                     .emitter_transform = request.particles->transform};
    }
    std::vector<ShaderProgramDiagnostic> diagnostics;
    const auto bound = m_render_host->material_binder->bind_material(
        *m_shader_materials, request.material,
        {.role = request.particles ? ShaderRole::ParticleProcess : ShaderRole::Simulation,
         .occurrence_uniform_overrides = request.uniforms,
         .occurrence_texture_overrides = request.textures,
         .standard_inputs = {.local_pointer = request.local_pointer,
                             .local_pointer_state = request.local_pointer_state},
         .simulation = request.particles ? nullptr : &inputs,
         .particle_process = request.particles ? &particles : nullptr},
        &diagnostics);
    if (!bound.ok || !bgfx::isValid(bound.program)) {
        core::Diagnostics errors;
        for (const auto& diagnostic : diagnostics)
            errors.push_back(
                {.code = "stage.simulation_program_unavailable", .message = diagnostic.message});
        if (errors.empty())
            errors.push_back({.code = "stage.simulation_program_unavailable",
                              .message = "Simulation Material failed to bind"});
        return Result::failure(std::move(errors));
    }
    return Result::success(bound.program.idx);
}

SimulationTextureBinding Renderer::simulation_texture(const SimulationSurfaceLease& target,
                                                      std::uint8_t attachment)
{
    return m_stage_surfaces->simulation_texture(target, attachment);
}

SimulationDiagnostics Renderer::simulation_diagnostics() const
{
    return m_render_host->simulations.diagnostics();
}

void Renderer::set_simulation_capability_for_test(
    std::optional<SimulationFloatCapability> capability)
{
    m_render_host->set_simulation_capability_for_test(capability);
}

bool Renderer::retained_stage_sample() const noexcept
{
    return m_stage_surfaces->retained_stage_sample();
}

core::Diagnostics Renderer::take_stage_diagnostics()
{
    return m_stage_surfaces->take_diagnostics();
}

HdrCapabilityDiagnostics Renderer::hdr_capability() const
{
    return m_render_host ? m_render_host->probe_hdr_capability()
                         : HdrCapabilityDiagnostics{
                               .supported = false, .reason = "Graphics device is not initialized."};
}

void Renderer::set_effect_memory_limit_for_test(std::optional<std::uint64_t> limit)
{
    if (m_render_host)
        m_render_host->set_effect_memory_limit_for_test(limit);
}

void Renderer::set_force_hdr_unsupported_for_test(std::optional<std::string> reason)
{
    if (m_render_host)
        m_render_host->set_force_hdr_unsupported_for_test(std::move(reason));
}

std::span<const StageOutputColorPipelineDiagnostics>
Renderer::stage_output_color_pipeline_diagnostics() const noexcept
{
    return m_stage_surfaces ? m_stage_surfaces->color_pipeline_diagnostics()
                            : std::span<const StageOutputColorPipelineDiagnostics>{};
}

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
StageOutputCost Renderer::stage_output_cost(const StageSurfacePass& pass) const
{
    if (!m_stage_surfaces)
        return {};
    return bgfx_backend::StageSurfaceExecutor::stage_output_cost(
        pass, hdr_capability(), pass.target && m_render_host->has_depth(pass.target->surface));
}

core::Result<void, core::Diagnostics>
Renderer::draw_stage_output_inspection(StageSurfacePass pass, RenderSurfaceLease& target)
{
    return m_stage_surfaces->draw_stage_output_inspection(std::move(pass), target);
}

void Renderer::set_editor_world_overlays(std::vector<EditorWorldOverlayOutput> outputs,
                                         std::vector<EditorGizmoDraw> overlapped_gizmos)
{
    if (!overlapped_gizmos.empty() && m_initialized && m_assets &&
        !bgfx::isValid(bgfx::ProgramHandle{m_editor_gizmo_program})) {
        const BgfxShaderLoader loader(*m_assets);
        m_editor_gizmo_program =
            loader
                .load_resolved_program("system:/editor-viewport/shaders/bgfx/" +
                                       std::string(loader.shader_variant()) + "/editor_gizmo")
                .idx;
    }
    m_stage_surfaces->set_editor_world_overlays(std::move(outputs), std::move(overlapped_gizmos),
                                                m_editor_gizmo_program);
}

void Renderer::draw_editor_world_grid(RenderSurface output, Rect viewport,
                                      WorldCompositionPass pass)
{
    const auto [view, clip, map] = m_world_composition->canvas_placement(viewport, pass);
    m_stage_surfaces->draw_editor_world_grid(output, viewport, view, clip);
}

void Renderer::draw_editor_world_outline(RenderSurface output, Rect viewport,
                                         WorldCompositionPass pass)
{
    const auto [view, clip, map] = m_world_composition->canvas_placement(viewport, pass);
    m_stage_surfaces->draw_editor_world_outline(output, viewport, view, clip);
}

void Renderer::draw_editor_world_gizmo(RenderSurface output, Rect viewport,
                                       WorldCompositionPass pass)
{
    const auto [view, clip, map] = m_world_composition->canvas_placement(viewport, pass);
    m_stage_surfaces->draw_editor_world_gizmo(output, viewport, view, clip);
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
    auto drawn = m_stage_surfaces->draw_stage_surface_passes(passes, render_layout, preflight);
    // Admission of a candidate says nothing about the live frame.
    if (!preflight)
        m_stage_surfaces->record_live_stage_result(drawn &&
                                                   !m_stage_surfaces->retained_stage_sample());
    return drawn;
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

bool Renderer::composite_world_transition_material(const MaterialId& material, float progress)
{
    return m_world_composition->composite_world_transition_material(material, progress);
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

void Renderer::draw_simulation_inspection(const SimulationSurfaceLease& lease,
                                          std::uint8_t attachment, std::uint8_t mode,
                                          float age_unit)
{
    const auto binding = simulation_texture(lease, attachment);
    const auto state1 =
        mode == 2 ? simulation_texture(lease, 1).texture : static_cast<std::uint16_t>(UINT16_MAX);
    QuadCommand command;
    command.rect = {0.0f, 0.0f, static_cast<float>(reference_width()),
                    static_cast<float>(reference_height())};
    m_geometry->submit_simulation_inspection(command, ViewGameTransition, binding.texture, state1,
                                             mode, age_unit);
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
