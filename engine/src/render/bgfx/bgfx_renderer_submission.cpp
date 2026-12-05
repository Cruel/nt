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
            struct MeshBuffers {
                bgfx::TransientVertexBuffer vertices;
                bgfx::TransientIndexBuffer indices;
            };
            std::vector<MeshBuffers> buffers;
            bool translucent = false;
            for (const auto& mesh : draw.meshes) {
                if (mesh.foremost != foremost || mesh.vertices.empty() || mesh.indices.empty())
                    continue;
                bgfx::TransientVertexBuffer vertices;
                bgfx::TransientIndexBuffer indices;
                if (!RenderPassContext::allocate_transient(
                        layout, static_cast<std::uint32_t>(mesh.vertices.size()),
                        static_cast<std::uint32_t>(mesh.indices.size()), vertices, indices))
                    continue;
                for (std::size_t j = 0; j < mesh.vertices.size(); ++j) {
                    auto vertex = mesh.vertices[j];
                    vertex.normal = core::transform_vector(draw.camera.view, vertex.normal);
                    std::memcpy(vertices.data + j * sizeof(EditorGizmoVertex), &vertex,
                                sizeof(vertex));
                }
                std::memcpy(indices.data, mesh.indices.data(),
                            mesh.indices.size() * sizeof(std::uint16_t));
                buffers.push_back({vertices, indices});
                translucent =
                    translucent || std::ranges::any_of(mesh.vertices, [](const auto& vertex) {
                        return vertex.color.a < 1.f;
                    });
            }
            // Resolve the nearest gizmo surface before blending. Otherwise a
            // rear triangle drawn before a front triangle contributes alpha
            // twice, exposing the tessellation at reduced opacity. Reuse the
            // same buffers and view; no additional render target is needed.
            const auto submit = [&](const MeshBuffers& mesh, std::uint64_t state) {
                for (const auto& clip : draw.clips) {
                    const auto l =
                        std::clamp(static_cast<int>(std::ceil(clip.x * sx)), left, right);
                    const auto t =
                        std::clamp(static_cast<int>(std::ceil(clip.y * sy)), top, bottom);
                    const auto r = std::clamp(
                        static_cast<int>(std::floor((clip.x + clip.width) * sx)), left, right);
                    const auto b = std::clamp(
                        static_cast<int>(std::floor((clip.y + clip.height) * sy)), top, bottom);
                    if (l >= r || t >= b)
                        continue;
                    bgfx::setTransform(model.data());
                    bgfx::setScissor(static_cast<std::uint16_t>(l + (capture ? 0 : fitted.x)),
                                     static_cast<std::uint16_t>(t + (capture ? 0 : fitted.y)),
                                     static_cast<std::uint16_t>(r - l),
                                     static_cast<std::uint16_t>(b - t));
                    bgfx::setState(state);
                    m_render_host->record_view(view);
                    m_render_host->pass(view).submit_transient(program, mesh.vertices,
                                                               mesh.indices);
                }
            };
            if (translucent) {
                for (const auto& mesh : buffers)
                    submit(mesh, BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LEQUAL);
            }
            for (const auto& mesh : buffers) {
                submit(mesh, BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                                 (translucent ? BGFX_STATE_DEPTH_TEST_EQUAL
                                              : BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LEQUAL) |
                                 BGFX_STATE_BLEND_FUNC_SEPARATE(
                                     BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA,
                                     BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));
            }
        }
    }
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
