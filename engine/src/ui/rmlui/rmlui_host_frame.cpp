#include "ui/rmlui/rmlui_host.hpp"

#include "render/bgfx/bgfx_renderer_internal.hpp"
#include "ui/rmlui/rmlui_input_sdl3.hpp"
#include "ui/rmlui/rmlui_render_interface_bgfx.hpp"
#include "ui/rmlui/rmlui_system_interface_sdl3.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>

#include <SDL3/SDL.h>
#include <RmlUi/Core/Core.h>
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/ElementDocument.h>
#include <bgfx/bgfx.h>

namespace noveltea::ui::rmlui {

void RmlUiHost::resize(const PresentationMetrics& presentation)
{
    if (!m_contexts.empty()) {
        if (m_pointer_inside) {
            SDL_Event leave{};
            leave.type = SDL_EVENT_WINDOW_MOUSE_LEAVE;
            for (auto& record : m_contexts) {
                set_context_clock(record.key);
                (void)process_sdl_event(*record.context, m_window, leave);
            }
        }
        for (const auto& [touch_id, _] : m_active_touches) {
            SDL_Event cancel{};
            cancel.type = SDL_EVENT_FINGER_CANCELED;
            cancel.tfinger.fingerID = touch_id;
            for (auto& record : m_contexts) {
                set_context_clock(record.key);
                (void)process_sdl_event(*record.context, m_window, cancel);
            }
        }
        for (const std::uint64_t touch_id : m_debugger_observed_touches) {
            if (m_active_touches.contains(touch_id))
                continue;
            SDL_Event cancel{};
            cancel.type = SDL_EVENT_FINGER_CANCELED;
            cancel.tfinger.fingerID = touch_id;
            for (auto& record : m_contexts) {
                set_context_clock(record.key);
                (void)process_sdl_event(*record.context, m_window, cancel);
            }
        }
    }
    reset_pointer_state();

    auto reconfigured = reconfigure_context_environment(presentation, m_user_settings, true);
    if (!reconfigured) {
        for (const auto& diagnostic : reconfigured.error()) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[runtime_ui] resize rejected: %s",
                         diagnostic.message.c_str());
        }
    }
}

core::Result<void, core::Diagnostics>
RmlUiHost::reconfigure_environment(const PresentationMetrics& presentation,
                                   const core::RuntimeUserSettings& settings)
{
    return reconfigure_context_environment(presentation, settings, true);
}

core::Result<RmlUiHost::PreparedEnvironment, core::Diagnostics>
RmlUiHost::prepare_environment(const PresentationMetrics& presentation,
                               const core::RuntimeUserSettings& settings,
                               bool force_media_query_refresh) const
{
    const ContextKey default_key{core::PresentationPlane::GameUi, 0,
                                 core::LayoutClockDomain::Gameplay, core::LayoutInputMode::Normal,
                                 core::MountedLayoutOwner::Gameplay};
    auto default_metrics = resolve_context_environment(default_key, presentation, settings);
    if (!default_metrics) {
        return core::Result<PreparedEnvironment, core::Diagnostics>::failure({{
            .code = "runtime_ui.context_metrics_invalid",
            .message = default_metrics.error(),
        }});
    }

    PreparedEnvironment prepared{
        .presentation = presentation,
        .user_settings = settings,
        .default_context_metrics = std::move(*default_metrics.value_if()),
        .context_metrics = {},
        .release_font_raster_resources = false,
        .force_media_query_refresh = force_media_query_refresh,
    };
    prepared.context_metrics.reserve(m_contexts.size());
    for (const auto& record : m_contexts) {
        auto resolved = resolve_context_environment(record.key, presentation, settings);
        if (!resolved) {
            return core::Result<PreparedEnvironment, core::Diagnostics>::failure({{
                .code = "runtime_ui.context_metrics_invalid",
                .message = record.name + ": " + resolved.error(),
            }});
        }
        auto* resolved_metrics = resolved.value_if();
        if (!resolved_metrics) {
            return core::Result<PreparedEnvironment, core::Diagnostics>::failure({{
                .code = "runtime_ui.context_metrics_invalid",
                .message = record.name + ": resolved metrics are unavailable",
            }});
        }
        prepared.release_font_raster_resources =
            prepared.release_font_raster_resources ||
            record.metrics.font_raster_scale != resolved_metrics->font_raster_scale;
        prepared.context_metrics.push_back(std::move(*resolved_metrics));
    }
    return core::Result<PreparedEnvironment, core::Diagnostics>::success(std::move(prepared));
}

void RmlUiHost::commit_environment(PreparedEnvironment prepared) noexcept
{
    m_presentation = std::move(prepared.presentation);
    m_user_settings = std::move(prepared.user_settings);
    m_default_context_metrics = std::move(prepared.default_context_metrics);
    for (std::size_t index = 0;
         index < m_contexts.size() && index < prepared.context_metrics.size(); ++index)
        m_contexts[index].metrics = std::move(prepared.context_metrics[index]);
    for (auto& record : m_contexts)
        apply_context_environment(*record.context, record.metrics,
                                  prepared.force_media_query_refresh);

    const ResolvedContextMetrics* projection_metrics = &m_default_context_metrics;
    const auto primary =
        std::find_if(m_contexts.begin(), m_contexts.end(),
                     [&](const auto& record) { return record.context == m_primary_context; });
    if (primary != m_contexts.end())
        projection_metrics = &primary->metrics;
    if (m_system_interface)
        m_system_interface->set_context_projection(m_presentation, *projection_metrics);
    for (auto& renderer : m_plane_renderers) {
        if (!renderer.bgfx || renderer.layout_surface)
            continue;
        const auto context =
            std::find_if(m_contexts.begin(), m_contexts.end(), [&](const auto& record) {
                const bool host_surface =
#if NOVELTEA_ENABLE_DEVTOOLS
                    record.context == m_debugger_host_context;
#else
                    false;
#endif
                return record.key.plane == renderer.plane &&
                       host_surface == renderer.host_surface &&
                       is_world_transition_source_context(
                           record.key, host::kWorldTransitionSourceCompositionGroup) ==
                           renderer.world_transition_source;
            });
        renderer.bgfx->resize(m_presentation, context == m_contexts.end()
                                                  ? m_default_context_metrics
                                                  : context->metrics);
    }
    if (m_rml_initialized && prepared.release_font_raster_resources)
        Rml::ReleaseFontRasterResources();
}

core::Result<void, core::Diagnostics>
RmlUiHost::reconfigure_user_settings(const core::RuntimeUserSettings& settings)
{
    return reconfigure_context_environment(m_presentation, settings, false);
}

core::Result<void, core::Diagnostics>
RmlUiHost::reconfigure_context_environment(const PresentationMetrics& presentation,
                                           const core::RuntimeUserSettings& settings,
                                           bool force_media_query_refresh)
{
    auto prepared = prepare_environment(presentation, settings, force_media_query_refresh);
    if (!prepared)
        return core::Result<void, core::Diagnostics>::failure(std::move(prepared).error());
    commit_environment(std::move(*prepared.value_if()));
    return core::Result<void, core::Diagnostics>::success();
}

void RmlUiHost::begin_frame(const core::RuntimeClockUpdate& clocks)
{
    m_benchmark_update_seconds = 0.0;
    m_benchmark_render_seconds = 0.0;
    m_rendered_contexts.clear();
    m_contexts_submitted_this_frame = 0;
    m_clocks = clocks;
    for (auto& renderer : m_plane_renderers)
        renderer.view_range_started = false;
}

void RmlUiHost::update_contexts()
{
    const auto start = m_benchmark_timing ? std::chrono::steady_clock::now()
                                          : std::chrono::steady_clock::time_point{};
    for (auto& record : m_contexts) {
        set_context_clock(record.key);
        Rml::Context* previous_cursor_context = m_active_cursor_context;
        m_active_cursor_context = record.context;
        record.context->Update();
        m_active_cursor_context = previous_cursor_context;
    }
    if (m_benchmark_timing)
        m_benchmark_update_seconds +=
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

void RmlUiHost::set_final_output_framebuffer(std::uint16_t framebuffer)
{
    m_final_output_framebuffer = framebuffer;
    configure_plane_output_framebuffers();
}

void RmlUiHost::set_postprocess_framebuffers(std::uint16_t world, std::uint16_t full_game)
{
    m_world_postprocess_framebuffer = world;
    m_full_game_postprocess_framebuffer = full_game;
    configure_plane_output_framebuffers();
}

void RmlUiHost::set_world_overlay_framebuffers(std::uint16_t source, std::uint16_t target,
                                               bool transition_active)
{
    m_world_transition_active = transition_active;
    m_world_transition_source_framebuffer = source;
    m_world_transition_target_framebuffer = target;
    m_world_transition_source_enabled = transition_active && source != UINT16_MAX;
    m_world_transition_target_enabled = transition_active && target != UINT16_MAX;
    configure_plane_output_framebuffers();
}

void RmlUiHost::configure_plane_output_framebuffers()
{
    for (auto& renderer : m_plane_renderers) {
        if (!renderer.bgfx || renderer.layout_surface)
            continue;

        std::uint16_t handle = UINT16_MAX;
        if (renderer.plane == core::PresentationPlane::WorldOverlay) {
            if (m_world_transition_active) {
                handle = renderer.world_transition_source ? m_world_transition_source_framebuffer
                                                          : m_world_transition_target_framebuffer;
            } else if (m_world_postprocess_framebuffer != UINT16_MAX) {
                handle = m_world_postprocess_framebuffer;
            } else if (m_full_game_postprocess_framebuffer != UINT16_MAX) {
                handle = m_full_game_postprocess_framebuffer;
            } else {
                handle = m_final_output_framebuffer;
            }
        } else if (renderer.plane != core::PresentationPlane::Debug) {
            handle = m_full_game_postprocess_framebuffer != UINT16_MAX
                         ? m_full_game_postprocess_framebuffer
                         : m_final_output_framebuffer;
        }

        const bool local = handle != UINT16_MAX && !renderer.host_surface;
        bgfx::FrameBufferHandle framebuffer = BGFX_INVALID_HANDLE;
        if (local)
            framebuffer = bgfx::FrameBufferHandle{handle};
        renderer.bgfx->set_output_framebuffer(framebuffer, m_presentation, local);
    }
}

void RmlUiHost::render_context(ContextRecord& record)
{
    // Lifecycle contexts remain address-stable after their documents are unloaded. Do not
    // submit a full-surface render pass for those empty contexts on every subsequent frame.
    // Update still runs, including the deferred RmlUi document-close cleanup.
    if (record.context->GetNumDocuments() == 0) {
        m_rendered_contexts.insert(record.context);
        return;
    }
    ++m_contexts_submitted_this_frame;
    const bool is_source = is_world_transition_source_context(
        record.key, host::kWorldTransitionSourceCompositionGroup);
    set_context_clock(record.key);
    const bool host_surface =
#if NOVELTEA_ENABLE_DEVTOOLS
        record.context == m_debugger_host_context;
#else
        false;
#endif
    const auto renderer = std::find_if(
        m_plane_renderers.begin(), m_plane_renderers.end(), [&](const PlaneRenderer& value) {
            return value.plane == record.key.plane && value.world_transition_source == is_source &&
                   value.host_surface == host_surface && !value.layout_surface;
        });
    if (renderer != m_plane_renderers.end() && renderer->bgfx) {
        renderer->bgfx->configure_context(m_presentation, record.metrics);
        renderer->bgfx->set_material_parameters(
            record.name, record.material_occurrence, record.material_parameters,
            record.material_textures, m_clocks, record.material_camera_zoom);
        renderer->bgfx->begin_frame(renderer->view_range_started);
        renderer->view_range_started = true;
    }
    if (m_context_render_observer)
        m_context_render_observer(record.key, record.metrics);
    const auto render_start = m_benchmark_timing ? std::chrono::steady_clock::now()
                                                 : std::chrono::steady_clock::time_point{};
    record.context->Render();
    if (m_benchmark_timing)
        m_benchmark_render_seconds +=
            std::chrono::duration<double>(std::chrono::steady_clock::now() - render_start).count();
    if (renderer != m_plane_renderers.end() && renderer->bgfx)
        renderer->bgfx->end_frame();
    m_rendered_contexts.insert(record.context);
}

std::optional<std::uint16_t> RmlUiHost::layout_surface_slot(Rml::Context* context) const noexcept
{
    const auto record = std::ranges::find(m_contexts, context, &ContextRecord::context);
    if (record == m_contexts.end() || !is_layout_surface_context(record->key))
        return std::nullopt;
    return static_cast<std::uint16_t>(record->key.compatibility_group);
}

bool RmlUiHost::render_layout_surface(Rml::Context* context, RenderSurfaceExtent extent,
                                      std::uint16_t framebuffer)
{
    return bool(submit_layout_surface(context, extent, framebuffer));
}

core::Result<void, core::Diagnostics> RmlUiHost::submit_layout_surface(Rml::Context* context,
                                                                       RenderSurfaceExtent extent,
                                                                       std::uint16_t framebuffer)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto record = std::ranges::find(m_contexts, context, &ContextRecord::context);
    if (record == m_contexts.end() || !is_layout_surface_context(record->key) || !extent.width ||
        !extent.height || framebuffer == UINT16_MAX)
        return Result::failure({{.code = "stage.layout_producer_missing",
                                 .message = "Invalid LayoutSurface context or framebuffer"}});
    if (record->metrics.layout_size.width != static_cast<int>(extent.width) ||
        record->metrics.layout_size.height != static_cast<int>(extent.height))
        return Result::failure({{.code = "stage.layout_surface_extent_mismatch",
                                 .message = "LayoutSurface framebuffer extent does not match "
                                            "its fixed logical dimensions"}});
    const auto renderer = std::ranges::find_if(m_plane_renderers, [&](const auto& value) {
        return value.layout_surface && value.layout_surface_slot == record->key.compatibility_group;
    });
    if (renderer == m_plane_renderers.end() || !renderer->bgfx)
        return Result::failure({{.code = "stage.layout_producer_unavailable",
                                 .message = "LayoutSurface renderer unavailable"}});
    auto presentation = m_presentation;
    presentation.ui_raster.size = {extent.width, extent.height};
    auto metrics = record->metrics;
    metrics.ui_raster_scale = {1.0f, 1.0f};
    metrics.font_raster_scale = 1.0f;
    auto& backend = *renderer->bgfx;
    backend.configure_context(presentation, metrics);
    backend.set_output_framebuffer(bgfx::FrameBufferHandle{framebuffer}, presentation, true);
    backend.configure_context(presentation, metrics);
    // The clear view is owned by this admitted panel slot. RmlUi's private
    // scheduler starts at the following view, with no late clear reservation.
    const auto view = bgfx_backend::layout_surface_first_view(
        static_cast<std::uint16_t>(renderer->layout_surface_slot));
    bgfx::setViewFrameBuffer(view, bgfx::FrameBufferHandle{framebuffer});
    bgfx::setViewRect(view, 0, 0, extent.width, extent.height);
    bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
    bgfx::setViewClear(view, BGFX_CLEAR_COLOR, 0x00000000);
    bgfx::touch(view);
    set_context_clock(record->key);
    backend.set_material_parameters(record->name, record->material_occurrence,
                                    record->material_parameters, record->material_textures,
                                    m_clocks, record->material_camera_zoom);
    backend.begin_frame(false);
    renderer->view_range_started = true;
    const bool rendered = context->Render();
    backend.end_frame();
    m_rendered_contexts.insert(context);
    if (!rendered)
        return Result::failure({{.code = "stage.layout_producer_failed",
                                 .message = "RmlUi Context rejected LayoutSurface rendering"}});
    return backend.frame_result();
}

void RmlUiHost::render_contexts(bool world_source_only, bool world_target_only,
                                bool include_debug_plane)
{
    for (auto& record : m_contexts) {
        if (is_layout_surface_context(record.key))
            continue;
        const bool is_world = record.key.plane == core::PresentationPlane::WorldOverlay;
        const bool is_source = is_world_transition_source_context(
            record.key, host::kWorldTransitionSourceCompositionGroup);
        if (m_rendered_contexts.contains(record.context))
            continue;
        if (m_world_transition_active && is_world) {
            const bool enabled =
                is_source ? m_world_transition_source_enabled : m_world_transition_target_enabled;
            if (!enabled)
                continue;
        }
        if (world_source_only && !is_source)
            continue;
        if (world_target_only && (!is_world || is_source))
            continue;
        if (!include_debug_plane && record.key.plane == core::PresentationPlane::Debug)
            continue;
        render_context(record);
    }
}

bool RmlUiHost::render_world_overlay_sequence(bool source,
                                              std::span<const std::int32_t> external_orders,
                                              const WorldOverlayExternalDraw& draw_external)
{
    if (m_world_transition_active) {
        const bool enabled =
            source ? m_world_transition_source_enabled : m_world_transition_target_enabled;
        if (!enabled)
            return external_orders.empty();
    }

    std::vector<ContextRecord*> ordered_contexts;
    for (auto& record : m_contexts) {
        if (record.key.plane != core::PresentationPlane::WorldOverlay ||
            m_rendered_contexts.contains(record.context) || !record.presentation_order)
            continue;
        const bool is_source = is_world_transition_source_context(
            record.key, host::kWorldTransitionSourceCompositionGroup);
        if (is_source == source)
            ordered_contexts.push_back(&record);
    }
    std::sort(ordered_contexts.begin(), ordered_contexts.end(),
              [](const auto* lhs, const auto* rhs) {
                  return std::tie(*lhs->presentation_order, lhs->name) <
                         std::tie(*rhs->presentation_order, rhs->name);
              });

    PlaneRenderer* plane_renderer = nullptr;
    const auto find_renderer = [&]() -> PlaneRenderer* {
        const auto found = std::find_if(
            m_plane_renderers.begin(), m_plane_renderers.end(), [&](const PlaneRenderer& value) {
                return value.plane == core::PresentationPlane::WorldOverlay &&
                       value.world_transition_source == source && !value.host_surface;
            });
        return found == m_plane_renderers.end() ? nullptr : &*found;
    };
    plane_renderer = find_renderer();
    if (!plane_renderer && !external_orders.empty()) {
        ContextKey key;
        key.plane = core::PresentationPlane::WorldOverlay;
        key.composition_group =
            source ? host::kWorldTransitionSourceCompositionGroup
                   : host::layout_composition_group(core::PresentationCompositionGroup::World);
        auto metrics = resolve_context_environment(key, m_presentation, m_user_settings);
        if (!metrics || !renderer_for(key, *metrics.value_if()))
            return false;
        configure_plane_output_framebuffers();
        plane_renderer = find_renderer();
    }

    std::size_t external_index = 0;
    std::size_t context_index = 0;
    const auto render_external_run = [&](std::size_t begin, std::size_t end) -> bool {
        if (begin >= end)
            return true;
        if (!draw_external)
            return false;
        if (!plane_renderer || !plane_renderer->bgfx) {
            if (m_headless_render) {
                for (std::size_t index = begin; index < end; ++index)
                    draw_external(index, 0);
                return true;
            }
            return false;
        }
        const auto view =
            plane_renderer->bgfx->reserve_external_pass(plane_renderer->view_range_started);
        if (!view)
            return false;
        plane_renderer->view_range_started = true;
        for (std::size_t index = begin; index < end; ++index)
            draw_external(index, *view);
        return true;
    };

    while (external_index < external_orders.size() && context_index < ordered_contexts.size()) {
        const auto external_order = external_orders[external_index];
        const auto context_order = *ordered_contexts[context_index]->presentation_order;
        if (external_order < context_order) {
            const auto begin = external_index;
            do {
                ++external_index;
            } while (external_index < external_orders.size() &&
                     external_orders[external_index] < context_order);
            if (!render_external_run(begin, external_index))
                return false;
        } else {
            render_context(*ordered_contexts[context_index++]);
        }
    }
    if (!render_external_run(external_index, external_orders.size()))
        return false;
    while (context_index < ordered_contexts.size())
        render_context(*ordered_contexts[context_index++]);

    if (source)
        render_contexts(true, false, true);
    else
        render_contexts(false, true, true);
    return true;
}

void RmlUiHost::render_world_overlay_source() { render_contexts(true, false, true); }

void RmlUiHost::render_world_overlay_target() { render_contexts(false, true, true); }

bool RmlUiHost::render_world_overlay_source(std::span<const std::int32_t> external_orders,
                                            const WorldOverlayExternalDraw& draw_external)
{
    return render_world_overlay_sequence(true, external_orders, draw_external);
}

bool RmlUiHost::render_world_overlay_target(std::span<const std::int32_t> external_orders,
                                            const WorldOverlayExternalDraw& draw_external)
{
    return render_world_overlay_sequence(false, external_orders, draw_external);
}

void RmlUiHost::end_frame(bool include_debug_plane)
{
    render_contexts(false, false, include_debug_plane);
    if (!m_perf_logging)
        return;
    const uint64_t now = SDL_GetTicks();
    if (m_last_context_perf_log_ms != 0 && now - m_last_context_perf_log_ms < 1000)
        return;
    m_last_context_perf_log_ms = now;
    std::size_t empty = 0;
    std::size_t documents = 0;
    std::size_t visible = 0;
    for (const auto& record : m_contexts) {
        const int count = record.context->GetNumDocuments();
        empty += count == 0 ? 1u : 0u;
        documents += static_cast<std::size_t>(count);
        for (int index = 0; index < count; ++index)
            if (const auto* document = record.context->GetDocument(index);
                document && document->IsVisible())
                ++visible;
    }
    const std::string report = "[ui-contexts] total=" + std::to_string(m_contexts.size()) +
                               " empty=" + std::to_string(empty) +
                               " docs=" + std::to_string(documents) +
                               " visible=" + std::to_string(visible) +
                               " submitted=" + std::to_string(m_contexts_submitted_this_frame);
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "%s", report.c_str());
}

void RmlUiHost::reset_backend_state()
{
    reset_pointer_state();
    m_rendered_contexts.clear();
    m_world_transition_active = false;
    m_world_transition_source_enabled = false;
    m_world_transition_target_enabled = false;
    m_world_transition_source_framebuffer = UINT16_MAX;
    m_world_transition_target_framebuffer = UINT16_MAX;
    m_world_postprocess_framebuffer = UINT16_MAX;
    m_full_game_postprocess_framebuffer = UINT16_MAX;
    m_final_output_framebuffer = UINT16_MAX;
}

} // namespace noveltea::ui::rmlui
