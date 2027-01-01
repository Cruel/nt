#include "bgfx_world_composition.hpp"

#include "bgfx_geometry_submission.hpp"
#include "bgfx_renderer_internal.hpp"
#include "render_host.hpp"

#include <SDL3/SDL_log.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace noveltea::bgfx_backend {
namespace {
static void make_ortho(float* out, float width, float height)
{
    std::memset(out, 0, sizeof(float) * 16);
    out[0] = 2.0f / width;
    out[5] = -2.0f / height;
    out[10] = 1.0f;
    out[12] = -1.0f;
    out[13] = 1.0f;
    out[15] = 1.0f;
}

bool transition_mode_uses_pass(WorldTransitionSceneMode mode, WorldCompositionPass pass)
{
    if (pass == WorldCompositionPass::Source)
        return mode != WorldTransitionSceneMode::TargetOnly;
    if (pass == WorldCompositionPass::Target)
        return mode != WorldTransitionSceneMode::SourceOnly;
    return false;
}

std::size_t transition_world_target_index(WorldCompositionPass pass)
{
    return pass == WorldCompositionPass::Source ? 0u : 1u;
}

std::size_t transition_scene_target_index(WorldTransitionSceneMode mode, WorldCompositionPass pass)
{
    if (mode == WorldTransitionSceneMode::Dual && pass == WorldCompositionPass::Target)
        return 1u;
    return 0u;
}

bgfx::ViewId transition_scene_composite_view(WorldCompositionPass pass)
{
    return pass == WorldCompositionPass::Source ? ViewWorldSourceSceneComposite
                                                : ViewWorldTargetSceneComposite;
}

const char* transition_scene_mode_name(WorldTransitionSceneMode mode)
{
    switch (mode) {
    case WorldTransitionSceneMode::SourceOnly:
        return "source-only";
    case WorldTransitionSceneMode::TargetOnly:
        return "target-only";
    case WorldTransitionSceneMode::Dual:
        return "dual";
    }
    return "unknown";
}

} // namespace

bool WorldComposition::configure_frame(std::uint32_t bar_color)
{
    const auto& host = m_presentation.host;
    const auto& viewport = m_presentation.viewport.host_framebuffer_rect;
    const bool capture_frame = m_render_host->screenshot_capture_frame_active();
    const auto capture_extent = m_render_host->screenshot_scene_extent();
    const auto fb_x = static_cast<uint16_t>(capture_frame ? 0 : viewport.x);
    const auto fb_y = static_cast<uint16_t>(capture_frame ? 0 : viewport.y);
    const auto fb_w = static_cast<uint16_t>(capture_frame ? capture_extent.width : viewport.width);
    const auto fb_h =
        static_cast<uint16_t>(capture_frame ? capture_extent.height : viewport.height);
    const auto clear_w =
        static_cast<uint16_t>(capture_frame ? capture_extent.width : host.framebuffer_size.width);
    const auto clear_h =
        static_cast<uint16_t>(capture_frame ? capture_extent.height : host.framebuffer_size.height);
    const std::optional<RenderSurface> final_surface =
        capture_frame ? std::optional{m_render_host->screenshot_scene_surface()} : std::nullopt;

    if (!bind_surface_target(ViewPresentationClear, final_surface))
        return false;
    bgfx::setViewClear(ViewPresentationClear, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, bar_color, 1.0f,
                       0);
    bgfx::setViewRect(ViewPresentationClear, 0, 0, clear_w, clear_h);
    touch_spatial_view(ViewPresentationClear);

    bgfx::setViewClear(ViewWorldSourceBackground, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x20242cff,
                       1.0f, 0);
    bgfx::setViewClear(ViewWorldSourceSceneComposite, BGFX_CLEAR_NONE);
    bgfx::setViewClear(ViewWorldTargetSceneComposite, BGFX_CLEAR_NONE);
    if (!prepare_ordinary_world_surface() ||
        !declare_surface_producer(m_world_color_target, ViewWorldTargetBackground,
                                  ViewWorldTargetContent) ||
        !configure_ordinary_world_surface())
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "[renderer] ordinary world color target is unavailable");
    for (const auto view :
         {ViewWorldSourceBackground, ViewWorldSourceContent, ViewWorldSourceSceneComposite,
          ViewWorldTargetSceneComposite, ViewWorldNativeOverlay, ViewWorldTransitionSourceComposite,
          ViewWorldTransitionTargetComposite, ViewGameTransition, ViewWorldPostprocessComposite,
          ViewGameUiUnderlay, ViewFullGamePostprocessComposite})
        bgfx::setViewRect(view, fb_x, fb_y, fb_w, fb_h);
    for (const auto view :
         {ViewWorldSourceBackground, ViewWorldSourceContent, ViewWorldTargetBackground,
          ViewWorldTargetContent, ViewWorldSourceSceneComposite, ViewWorldTargetSceneComposite,
          ViewWorldNativeOverlay, ViewWorldTransitionSourceComposite,
          ViewWorldTransitionTargetComposite, ViewGameTransition, ViewWorldPostprocessComposite,
          ViewGameUiUnderlay, ViewFullGamePostprocessComposite})
        bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
    for (const auto view :
         {ViewWorldSourceBackground, ViewWorldSourceContent, ViewWorldSourceSceneComposite,
          ViewWorldTargetSceneComposite, ViewWorldNativeOverlay, ViewWorldTransitionSourceComposite,
          ViewWorldTransitionTargetComposite, ViewGameTransition, ViewWorldPostprocessComposite,
          ViewGameUiUnderlay, ViewActiveText, ViewFullGamePostprocessComposite})
        if (!bind_surface_target(view, final_surface))
            return false;
    if (!bind_surface_target(ViewPostprocessSceneClear, std::nullopt))
        return false;
    bgfx::setViewClear(ViewPostprocessSceneClear, BGFX_CLEAR_NONE);

    bgfx::setViewRect(ViewTextLab, fb_x, fb_y, fb_w, fb_h);
    bgfx::setViewRect(ViewActiveText, fb_x, fb_y, fb_w, fb_h);
    bgfx::setViewMode(ViewActiveText, bgfx::ViewMode::Sequential);
    bgfx::setViewRect(ViewDebugUI, 0, 0, static_cast<uint16_t>(host.framebuffer_size.width),
                      static_cast<uint16_t>(host.framebuffer_size.height));
    // ViewScreenshotPresent shares this view ID, and bgfx keeps its clear after the capture frame.
    bgfx::setViewClear(ViewDebugUI, BGFX_CLEAR_NONE);

    float ortho[16];
    make_ortho(ortho, static_cast<float>(m_presentation.reference.size.width),
               static_cast<float>(m_presentation.reference.size.height));
    for (const auto view :
         {ViewWorldSourceBackground, ViewWorldSourceContent, ViewWorldTargetBackground,
          ViewWorldTargetContent, ViewWorldSourceSceneComposite, ViewWorldTargetSceneComposite,
          ViewWorldNativeOverlay, ViewWorldTransitionSourceComposite,
          ViewWorldTransitionTargetComposite, ViewGameTransition, ViewWorldPostprocessComposite,
          ViewGameUiUnderlay, ViewFullGamePostprocessComposite})
        bgfx::setViewTransform(view, nullptr, ortho);
    bgfx::setViewTransform(ViewPostprocessSceneClear, nullptr, ortho);
    bgfx::setViewTransform(ViewTextLab, nullptr, ortho);
    bgfx::setViewTransform(ViewActiveText, nullptr, ortho);

    return true;
}

void WorldComposition::touch_spatial_view(std::uint16_t view)
{
    m_render_host->record_view(view);
    m_render_host->pass(view).touch();
}

WorldComposition::CanvasPlacement
WorldComposition::canvas_placement(Rect viewport, WorldCompositionPass pass) const
{
    const auto view = pass == WorldCompositionPass::Source           ? ViewWorldSourceContent
                      : pass == WorldCompositionPass::GameUiUnderlay ? ViewGameUiUnderlay
                                                                     : ViewWorldTargetContent;
    auto raster = world_raster().size;
    if (pass == WorldCompositionPass::GameUiUnderlay)
        raster = {ui_raster_width(), ui_raster_height()};
    else if (pass == WorldCompositionPass::Source || pass == WorldCompositionPass::Target)
        raster = {m_world_transition_world_width, m_world_transition_world_height};
    const auto sx = static_cast<float>(raster.width) / reference_width();
    const auto sy = static_cast<float>(raster.height) / reference_height();
    auto scissor = RasterizationPolicy::clip_scissor(
        RasterizationPolicy::contain_transformed_scissor(
            {viewport.x * sx, viewport.y * sy, viewport.width * sx, viewport.height * sy}),
        raster.width, raster.height);
    Vec2 offset{};
    // The UI underlay normally draws into the fitted backbuffer viewport.
    // Capture and full-game postprocessing instead use viewport-local targets.
    if (pass == WorldCompositionPass::GameUiUnderlay &&
        !m_render_host->screenshot_capture_frame_active() &&
        m_active_postprocess_scope != PostprocessScope::FullGameViewport) {
        const auto& host = m_presentation.viewport.host_framebuffer_rect;
        scissor.x += host.x;
        scissor.y += host.y;
        offset = {static_cast<float>(host.x), static_cast<float>(host.y)};
    }
    return {view, scissor, {{sx, sy}, offset}};
}

void WorldComposition::configure_world_overlay(std::uint16_t view) const
{
    float ortho[16];
    make_ortho(ortho, static_cast<float>(reference_width()),
               static_cast<float>(reference_height()));
    bgfx::setViewTransform(view, nullptr, ortho);
}

QuadLayerViews WorldComposition::game_layer_views()
{
    return {ViewGameLayerBackground, ViewGameLayerMain, ViewGameLayerForeground,
            ViewGameLayerUIOverlay};
}

QuadLayerViews WorldComposition::world_layer_views(WorldCompositionPass pass)
{
    switch (pass) {
    case WorldCompositionPass::Ordinary:
        return {ViewWorldTargetBackground, ViewWorldTargetContent, ViewWorldNativeOverlay,
                ViewWorldTargetContent};
    case WorldCompositionPass::Source:
        return {ViewWorldSourceBackground, ViewWorldSourceContent, ViewWorldSourceContent,
                ViewWorldSourceContent};
    case WorldCompositionPass::Target:
        return {ViewWorldTargetBackground, ViewWorldTargetContent, ViewWorldTargetContent,
                ViewWorldTargetContent};
    case WorldCompositionPass::GameUiUnderlay:
        return {ViewGameUiUnderlay, ViewGameUiUnderlay, ViewGameUiUnderlay, ViewGameUiUnderlay};
    }
    return {ViewWorldTargetContent, ViewWorldTargetContent, ViewWorldTargetContent,
            ViewWorldTargetContent};
}

bool WorldComposition::prepare_ordinary_world_surface()
{
    if (!m_initialized)
        return false;
    const auto width = static_cast<std::uint16_t>(std::max(world_raster().size.width, 1));
    const auto height = static_cast<std::uint16_t>(std::max(world_raster().size.height, 1));
    const bool valid = valid_surface(m_world_color_target) && m_world_color_width == width &&
                       m_world_color_height == height &&
                       m_world_color_policy == world_raster().policy;
    if (!valid) {
        destroy_ordinary_world_surface();
        if (!allocate_surface(m_world_color_target, width, height))
            return false;
        m_world_color_width = width;
        m_world_color_height = height;
        m_world_color_policy = world_raster().policy;
        SDL_Log("[renderer] allocated world color target %ux%u policy=%s", width, height,
                m_world_color_policy == WorldRasterPolicy::Capped ? "capped" : "native");
    }
    return true;
}

bool WorldComposition::allocate_surface(RenderSurface& surface, std::uint16_t width,
                                        std::uint16_t height)
{
    const auto result = m_render_host->create_color_surface({width, height});
    if (!result) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[renderer] %s: %s", result.error().code.c_str(),
                     result.error().message.c_str());
        return false;
    }
    surface = result.value();
    return true;
}

bool WorldComposition::release_surface(RenderSurface& surface)
{
    const bool released = m_render_host->release_surface(surface);
    surface = {};
    return released;
}

bool WorldComposition::valid_surface(RenderSurface surface) const
{
    return m_render_host->live(surface);
}

std::uint16_t WorldComposition::surface_texture(RenderSurface surface) const
{
    return m_render_host->texture_index(surface);
}

std::uint16_t WorldComposition::surface_framebuffer(RenderSurface surface) const
{
    return m_render_host->framebuffer_index(surface);
}

bool WorldComposition::declare_surface_producer(RenderSurface surface, std::uint16_t first_view,
                                                std::uint16_t final_view)
{
    const auto result = m_render_host->declare_producer(surface, first_view, final_view);
    if (!result)
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[renderer] %s: %s", result.error().code.c_str(),
                     result.error().message.c_str());
    return static_cast<bool>(result);
}

bool WorldComposition::bind_surface_target(std::uint16_t view, std::optional<RenderSurface> target)
{
    const auto result = m_render_host->pass(view).set_target(target);
    if (!result)
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[renderer] %s: %s", result.error().code.c_str(),
                     result.error().message.c_str());
    return static_cast<bool>(result);
}

std::uint16_t WorldComposition::sample_surface(RenderSurface surface, std::uint16_t view,
                                               std::optional<RenderSurface> output) const
{
    const auto result = m_render_host->sampler_texture(surface, view, output);
    if (!result) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[renderer] %s: %s", result.error().code.c_str(),
                     result.error().message.c_str());
        return UINT16_MAX;
    }
    return result.value().idx;
}

bool WorldComposition::configure_ordinary_world_surface()
{
    if (!valid_surface(m_world_color_target))
        return false;
    for (const auto view : {ViewWorldTargetBackground, ViewWorldTargetContent}) {
        if (!bind_surface_target(view, m_world_color_target))
            return false;
        bgfx::setViewRect(view, 0, 0, m_world_color_width, m_world_color_height);
    }
    bgfx::setViewClear(ViewWorldTargetBackground, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x20242cff,
                       1.0f, 0);
    touch_spatial_view(ViewWorldTargetBackground);
    touch_spatial_view(ViewWorldTargetContent);
    return true;
}

void WorldComposition::composite_ordinary_world_surface()
{
    if (!m_initialized || !valid_surface(m_world_color_target))
        return;
    QuadCommand command;
    command.rect = {0.0f, 0.0f, static_cast<float>(reference_width()),
                    static_cast<float>(reference_height())};
    command.texture = Texture{sample_surface(m_world_color_target, ViewWorldOrdinaryComposite)};
    if (!command.texture.valid())
        return;
    command.texture_sampler = MaterialTextureSampler::ClampLinear;
    command.uv = RenderHost::surface_uv();
    command.color = {1.0f, 1.0f, 1.0f, 1.0f};
    m_geometry.submit_premultiplied_quad(command, ViewWorldOrdinaryComposite, true);
}

void WorldComposition::set_postprocess_material(std::optional<MaterialId> material,
                                                PostprocessScope scope)
{
    if (m_postprocess_material == material && m_postprocess_material_scope == scope)
        return;
    m_postprocess_material = std::move(material);
    m_postprocess_material_scope = scope;
    m_active_postprocess_scope.reset();
    if (!m_postprocess_material)
        destroy_postprocess_surface();
}

void WorldComposition::set_runtime_postprocess_stack(std::vector<RuntimePostprocessPass> passes)
{
    if (m_runtime_postprocess_stack == passes)
        return;
    m_runtime_postprocess_stack = std::move(passes);
    std::erase_if(m_postprocess_epochs, [&](const auto& entry) {
        return std::none_of(m_runtime_postprocess_stack.begin(), m_runtime_postprocess_stack.end(),
                            [&](const RuntimePostprocessPass& pass) {
                                return entry.first.starts_with(pass.stable_identity + "/");
                            });
    });
    m_active_postprocess_scope.reset();
    if (m_runtime_postprocess_stack.empty() && !m_postprocess_material)
        destroy_postprocess_surface();
}

void WorldComposition::set_runtime_material_times(float gameplay_seconds, float unscaled_seconds,
                                                  float camera_zoom) noexcept
{
    m_runtime_gameplay_seconds = std::max(gameplay_seconds, 0.0f);
    m_runtime_unscaled_seconds = std::max(unscaled_seconds, 0.0f);
    m_runtime_camera_zoom = std::isfinite(camera_zoom) && camera_zoom > 0.0f ? camera_zoom : 1.0f;
}

bool WorldComposition::prepare_postprocess_surface(bool full_world_transition)
{
    m_active_postprocess_scope.reset();
    if (m_runtime_postprocess_stack.empty() && !m_postprocess_material) {
        destroy_postprocess_surface();
        return true;
    }
    if (!m_initialized || !m_shader_materials || !m_render_host->material_binder)
        return false;

    std::vector<RuntimePostprocessPass> tooling_pass;
    const std::vector<RuntimePostprocessPass>* passes = &m_runtime_postprocess_stack;
    if (passes->empty() && m_postprocess_material) {
        const MaterialDefinition* material =
            find_material(*m_shader_materials, *m_postprocess_material);
        if (material == nullptr || material->role != ShaderRole::Postprocess) {
            SDL_LogError(
                SDL_LOG_CATEGORY_APPLICATION,
                "[renderer] active postprocess material '%s' is missing or not postprocess",
                m_postprocess_material->string().c_str());
            destroy_postprocess_surface();
            return false;
        }
        tooling_pass.push_back(RuntimePostprocessPass{
            "tooling", *m_postprocess_material, m_postprocess_material_scope, {}, {}});
        passes = &tooling_pass;
    }

    std::size_t world_count = 0;
    std::size_t full_count = 0;
    for (const auto& pass : *passes) {
        const MaterialDefinition* material = find_material(*m_shader_materials, pass.material);
        if (material == nullptr || material->role != ShaderRole::Postprocess) {
            SDL_LogError(
                SDL_LOG_CATEGORY_APPLICATION,
                "[renderer] runtime postprocess material '%s' is missing or not postprocess",
                pass.material.string().c_str());
            destroy_postprocess_surface();
            return false;
        }
        if (pass.scope == PostprocessScope::World)
            ++world_count;
        else
            ++full_count;
    }
    if (world_count > 4 || full_count > 4) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "[renderer] postprocess stack exceeds four effects per scope");
        destroy_postprocess_surface();
        return false;
    }

    const auto width = static_cast<std::uint16_t>(std::max(ui_raster_width(), 1));
    const auto height = static_cast<std::uint16_t>(std::max(ui_raster_height(), 1));
    const auto valid_target = [this](RenderSurface target) { return valid_surface(target); };
    const auto intermediate_count = [](std::size_t passes) { return passes ? passes - 1 : 0; };
    const auto needs_intermediate = [&](std::size_t index) {
        return index < 3 ? index < intermediate_count(world_count)
                         : index - 3 < intermediate_count(full_count);
    };
    bool intermediates_valid = true;
    for (std::size_t index = 0; index < m_postprocess_intermediate_targets.size(); ++index)
        intermediates_valid &=
            needs_intermediate(index) == valid_target(m_postprocess_intermediate_targets[index]);
    const bool valid = m_postprocess_scene_width == width && m_postprocess_scene_height == height &&
                       (!world_count || valid_target(m_postprocess_scene_targets[0])) &&
                       (!full_count || valid_target(m_postprocess_scene_targets[1])) &&
                       intermediates_valid;
    if (!valid) {
        destroy_postprocess_surface();
        const auto create_target = [&](RenderSurface& target) {
            return allocate_surface(target, width, height);
        };
        if ((world_count && !create_target(m_postprocess_scene_targets[0])) ||
            (full_count && !create_target(m_postprocess_scene_targets[1]))) {
            destroy_postprocess_surface();
            return false;
        }
        for (std::size_t index = 0; index < m_postprocess_intermediate_targets.size(); ++index) {
            if (needs_intermediate(index) &&
                !create_target(m_postprocess_intermediate_targets[index])) {
                destroy_postprocess_surface();
                return false;
            }
        }
        m_postprocess_scene_width = width;
        m_postprocess_scene_height = height;
        ++m_postprocess_surface_diagnostics.allocations;
        SDL_Log("[renderer] allocated postprocess stack targets %ux%u world=%llu full=%llu", width,
                height, static_cast<unsigned long long>(world_count),
                static_cast<unsigned long long>(full_count));
    } else {
        ++m_postprocess_surface_diagnostics.reuses;
    }

    std::vector<RenderPassDeclaration> plan;
    if (world_count)
        plan.push_back(
            {m_postprocess_scene_targets[0], {}, ViewPostprocessSceneClear, ViewGameTransition});
    for (std::size_t scope = 0; scope < 2; ++scope) {
        const auto count = scope == 0 ? world_count : full_count;
        if (!count)
            continue;
        if (scope == 1 && !world_count)
            plan.push_back({m_postprocess_scene_targets[1],
                            {},
                            ViewPostprocessSceneClear,
                            ViewTransitionUiEnd});
        auto input = m_postprocess_scene_targets[scope];
        const auto first_view =
            scope == 0 ? ViewWorldPostprocessBegin : ViewFullGamePostprocessBegin;
        for (std::size_t index = 0; index < count; ++index) {
            const auto view = static_cast<bgfx::ViewId>(first_view + index);
            if (index + 1 < count) {
                const auto output = m_postprocess_intermediate_targets[scope * 3 + index];
                plan.push_back({output, {input}, view, view});
                input = output;
            } else if (scope == 0 && full_count) {
                plan.push_back(
                    {m_postprocess_scene_targets[1], {input}, view, ViewTransitionUiEnd});
            } else {
                plan.push_back({std::nullopt, {input}, view, view});
            }
        }
    }
    const auto planned = m_render_host->declare_passes(plan);
    if (!planned) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[renderer] %s: %s",
                     planned.error().code.c_str(), planned.error().message.c_str());
        destroy_postprocess_surface();
        return false;
    }
    const auto capture_target =
        world_count ? m_postprocess_scene_targets[0] : m_postprocess_scene_targets[1];
    if (!bind_surface_target(ViewPostprocessSceneClear, capture_target))
        return false;
    bgfx::setViewRect(ViewPostprocessSceneClear, 0, 0, width, height);
    bgfx::setViewClear(ViewPostprocessSceneClear, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x20242cff,
                       1.0f, 0);
    touch_spatial_view(ViewPostprocessSceneClear);

    const auto route_to_capture = [&](bgfx::ViewId view) {
        if (!bind_surface_target(view, capture_target))
            return false;
        bgfx::setViewRect(view, 0, 0, width, height);
        return true;
    };
    if (full_world_transition) {
        if (!route_to_capture(ViewWorldTransitionSourceComposite) ||
            !route_to_capture(ViewWorldTransitionTargetComposite) ||
            !route_to_capture(ViewGameTransition))
            return false;
    } else {
        if (!route_to_capture(ViewWorldOrdinaryComposite) ||
            !route_to_capture(ViewWorldNativeOverlay))
            return false;
    }

    if (full_count) {
        for (const auto view : {ViewGameUiUnderlay, ViewActiveText}) {
            if (!bind_surface_target(view, m_postprocess_scene_targets[1]))
                return false;
            bgfx::setViewRect(view, 0, 0, width, height);
        }
    }

    m_active_postprocess_scope =
        full_count ? PostprocessScope::FullGameViewport : PostprocessScope::World;
    m_postprocess_surface_diagnostics.active = true;
    return true;
}

void WorldComposition::composite_postprocess_surface(PostprocessScope scope)
{
    if (!m_initialized || !m_active_postprocess_scope)
        return;

    std::vector<RuntimePostprocessPass> tooling_pass;
    const std::vector<RuntimePostprocessPass>* all_passes = &m_runtime_postprocess_stack;
    if (all_passes->empty() && m_postprocess_material && m_shader_materials) {
        const auto* material = find_material(*m_shader_materials, *m_postprocess_material);
        if (!material)
            return;
        tooling_pass.push_back(RuntimePostprocessPass{
            "tooling", *m_postprocess_material, m_postprocess_material_scope, {}, {}});
        all_passes = &tooling_pass;
    }
    std::vector<const RuntimePostprocessPass*> passes;
    for (const auto& pass : *all_passes)
        if (pass.scope == scope)
            passes.push_back(&pass);
    if (passes.empty())
        return;

    const std::size_t scope_index = scope == PostprocessScope::World ? 0u : 1u;
    if (!bgfx::isValid(
            bgfx::TextureHandle{surface_texture(m_postprocess_scene_targets[scope_index])}))
        return;
    const bool full_scope_present =
        std::any_of(all_passes->begin(), all_passes->end(), [](const RuntimePostprocessPass& pass) {
            return pass.scope == PostprocessScope::FullGameViewport;
        });
    RenderSurface input_surface = m_postprocess_scene_targets[scope_index];
    const bgfx::ViewId first_view =
        scope == PostprocessScope::World ? ViewWorldPostprocessBegin : ViewFullGamePostprocessBegin;
    for (std::size_t index = 0; index < passes.size(); ++index) {
        const auto& pass = *passes[index];
        QuadCommand command;
        command.rect = {0.0f, 0.0f, static_cast<float>(reference_width()),
                        static_cast<float>(reference_height())};
        const auto view = static_cast<bgfx::ViewId>(first_view + index);
        command.texture_sampler = MaterialTextureSampler::ClampLinear;
        command.material = pass.material;
        command.uv = RenderHost::surface_uv();
        command.color = {1.0f, 1.0f, 1.0f, 1.0f};
        command.material_texture_overrides = pass.textures;
        for (const auto& parameter : pass.uniforms) {
            std::optional<ShaderUniformValue> value = parameter.value;
            if (!value && parameter.facet) {
                float resolved = 0.0f;
                switch (*parameter.facet) {
                case RuntimeMaterialFacet::OccurrenceTime: {
                    const float now = parameter.clock == RuntimeMaterialClock::Gameplay
                                          ? m_runtime_gameplay_seconds
                                          : m_runtime_unscaled_seconds;
                    const std::string key = pass.stable_identity + "/" + parameter.name + "/" +
                                            std::to_string(static_cast<unsigned>(parameter.clock));
                    const auto [epoch, _] = m_postprocess_epochs.try_emplace(key, now);
                    resolved = std::max(0.0f, now - epoch->second);
                    break;
                }
                case RuntimeMaterialFacet::PaintWidth:
                    resolved = command.rect.width;
                    break;
                case RuntimeMaterialFacet::PaintHeight:
                    resolved = command.rect.height;
                    break;
                case RuntimeMaterialFacet::ViewportWidth:
                    resolved = m_shader_standard_inputs.viewport_pixel_dimensions.x;
                    break;
                case RuntimeMaterialFacet::ViewportHeight:
                    resolved = m_shader_standard_inputs.viewport_pixel_dimensions.y;
                    break;
                case RuntimeMaterialFacet::CameraZoom:
                    resolved = m_runtime_camera_zoom;
                    break;
                }
                value = ShaderUniformValue{resolved};
            }
            if (value)
                command.material_uniform_overrides.push_back(
                    MaterialUniformOverride{parameter.name, std::move(*value)});
        }

        const bool last = index + 1 == passes.size();
        std::optional<RenderSurface> output_surface;
        bool local_output = false;
        if (!last) {
            const auto& target = m_postprocess_intermediate_targets[scope_index * 3 + index];
            output_surface = target;
            local_output = true;
        } else if (scope == PostprocessScope::World && full_scope_present) {
            const auto& target = m_postprocess_scene_targets[1];
            output_surface = target;
            local_output = true;
        } else {
            if (m_render_host->screenshot_capture_frame_active())
                output_surface = m_render_host->screenshot_scene_surface();
        }
        if (!bind_surface_target(view, output_surface))
            return;
        command.texture = Texture{sample_surface(input_surface, view, output_surface)};
        if (!command.texture.valid())
            return;
        if (local_output)
            bgfx::setViewRect(view, 0, 0, m_postprocess_scene_width, m_postprocess_scene_height);
        if (!m_geometry.submit_postprocess_quad(command, view, input_surface, output_surface))
            m_geometry.submit_copy_quad(command, view);
        if (output_surface)
            input_surface = *output_surface;
    }
}

void WorldComposition::composite_postprocess_surface()
{
    if (m_active_postprocess_scope)
        composite_postprocess_surface(*m_active_postprocess_scope);
}

void WorldComposition::destroy_postprocess_surface()
{
    bool retired = false;
    const auto destroy_target = [&](RenderSurface& target) {
        if (release_surface(target))
            retired = true;
    };
    for (auto& target : m_postprocess_scene_targets)
        destroy_target(target);
    for (auto& target : m_postprocess_intermediate_targets)
        destroy_target(target);
    if (retired)
        ++m_postprocess_surface_diagnostics.retirements;
    m_postprocess_scene_width = 0;
    m_postprocess_scene_height = 0;
    m_active_postprocess_scope.reset();
    m_postprocess_surface_diagnostics.active = false;
}

void WorldComposition::retire_postprocess_surface() { destroy_postprocess_surface(); }

std::optional<PostprocessScope> WorldComposition::active_postprocess_scope() const noexcept
{
    return m_active_postprocess_scope;
}

std::uint16_t WorldComposition::postprocess_framebuffer() const noexcept
{
    return m_active_postprocess_scope ? postprocess_framebuffer(*m_active_postprocess_scope)
                                      : UINT16_MAX;
}

std::uint16_t WorldComposition::postprocess_framebuffer(PostprocessScope scope) const noexcept
{
    bool active =
        std::any_of(m_runtime_postprocess_stack.begin(), m_runtime_postprocess_stack.end(),
                    [&](const RuntimePostprocessPass& pass) { return pass.scope == scope; });
    if (!active && m_runtime_postprocess_stack.empty() && m_postprocess_material &&
        m_shader_materials) {
        const auto* material = find_material(*m_shader_materials, *m_postprocess_material);
        active = material != nullptr && material->role == ShaderRole::Postprocess &&
                 m_postprocess_material_scope == scope;
    }
    const std::size_t index = scope == PostprocessScope::World ? 0u : 1u;
    return active ? surface_framebuffer(m_postprocess_scene_targets[index]) : UINT16_MAX;
}

bool WorldComposition::prepare_world_transition_surfaces(WorldTransitionSceneMode mode)
{
    if (admit_world_transition_surfaces(mode, true))
        return true;
    // A resize can exhaust the pool while both old and replacement targets
    // are live. Keep drawing the admitted transition at its prior extent.
    return m_world_transition_scene_count != 0 &&
           admit_world_transition_surfaces(mode, true, {}, true);
}

bool WorldComposition::reserve_world_transition_surfaces(WorldTransitionSceneMode mode,
                                                         const std::function<bool()>& admit)
{
    return admit_world_transition_surfaces(mode, false, admit);
}

bool WorldComposition::admit_world_transition_surfaces(WorldTransitionSceneMode mode,
                                                       bool bind_passes,
                                                       const std::function<bool()>& admit,
                                                       bool reuse_extent)
{
    if (!m_initialized)
        return false;
    const auto world_width =
        reuse_extent ? m_world_transition_world_width
                     : static_cast<std::uint16_t>(std::max(world_raster().size.width, 1));
    const auto world_height =
        reuse_extent ? m_world_transition_world_height
                     : static_cast<std::uint16_t>(std::max(world_raster().size.height, 1));
    const auto scene_width = reuse_extent
                                 ? m_world_transition_scene_width
                                 : static_cast<std::uint16_t>(std::max(ui_raster_width(), 1));
    const auto scene_height = reuse_extent
                                  ? m_world_transition_scene_height
                                  : static_cast<std::uint16_t>(std::max(ui_raster_height(), 1));
    const auto world_policy =
        reuse_extent ? m_world_transition_world_policy : world_raster().policy;
    const std::uint8_t required_scene_count = mode == WorldTransitionSceneMode::Dual ? 2u : 1u;
    const auto valid_target = [this](RenderSurface target) { return valid_surface(target); };
    const auto destroy_target = [this](RenderSurface& target, std::uint64_t& retirements) {
        if (release_surface(target))
            ++retirements;
    };

    const bool world_dimensions_changed = m_world_transition_world_width != world_width ||
                                          m_world_transition_world_height != world_height ||
                                          m_world_transition_world_policy != world_policy;
    const bool scene_dimensions_changed = m_world_transition_scene_width != scene_width ||
                                          m_world_transition_scene_height != scene_height;
    auto world_targets = world_dimensions_changed ? std::array<RenderSurface, 2>{}
                                                  : m_world_transition_world_targets;
    auto scene_targets = scene_dimensions_changed ? std::array<RenderSurface, 2>{}
                                                  : m_world_transition_scene_targets;
    std::vector<RenderSurface> allocated;
    auto counters = m_world_transition_surface_diagnostics;
    const auto rollback = [&]() {
        for (auto target : allocated)
            (void)release_surface(target);
        return false;
    };
    for (auto& target : world_targets) {
        if (valid_target(target)) {
            ++counters.world_target_reuses;
            continue;
        }
        if (!allocate_surface(target, world_width, world_height))
            return rollback();
        allocated.push_back(target);
        ++counters.world_target_allocations;
    }

    for (std::size_t index = 0; index < required_scene_count; ++index) {
        auto& target = scene_targets[index];
        if (valid_target(target)) {
            ++counters.native_scene_target_reuses;
            continue;
        }
        if (!allocate_surface(target, scene_width, scene_height))
            return rollback();
        allocated.push_back(target);
        ++counters.native_scene_target_allocations;
    }
    for (std::size_t index = required_scene_count; index < scene_targets.size(); ++index)
        scene_targets[index] = {};

    if (bind_passes) {
        std::vector<RenderPassDeclaration> declarations{
            {world_targets[0], {}, ViewWorldSourceBackground, ViewWorldSourceContent},
            {world_targets[1], {}, ViewWorldTargetBackground, ViewWorldTargetContent}};
        for (const auto pass : {WorldCompositionPass::Source, WorldCompositionPass::Target}) {
            if (!transition_mode_uses_pass(mode, pass))
                continue;
            const auto index = transition_scene_target_index(mode, pass);
            const auto view = transition_scene_composite_view(pass);
            declarations.push_back({scene_targets[index],
                                    {world_targets[transition_world_target_index(pass)]},
                                    view,
                                    static_cast<std::uint16_t>(pass == WorldCompositionPass::Source
                                                                   ? ViewWorldSourceOverlayEnd
                                                                   : ViewWorldTargetOverlayEnd)});
        }
        if (!m_render_host->declare_passes(declarations))
            return rollback();
        const auto bind_world = [&](bgfx::ViewId background, bgfx::ViewId content,
                                    RenderSurface target) {
            return bind_surface_target(background, target) && bind_surface_target(content, target);
        };
        if (!bind_world(ViewWorldSourceBackground, ViewWorldSourceContent, world_targets[0]) ||
            !bind_world(ViewWorldTargetBackground, ViewWorldTargetContent, world_targets[1]))
            return rollback();
        for (const auto pass : {WorldCompositionPass::Source, WorldCompositionPass::Target})
            if (transition_mode_uses_pass(mode, pass) &&
                !bind_surface_target(transition_scene_composite_view(pass),
                                     scene_targets[transition_scene_target_index(mode, pass)]))
                return rollback();
    }

    if (admit && !admit())
        return rollback();

    // Only retire the previous generations after all replacement allocations
    // and pass declarations have been admitted.
    for (auto target : m_world_transition_world_targets)
        if (std::ranges::find(world_targets, target) == world_targets.end())
            destroy_target(target, counters.world_target_retirements);
    for (auto target : m_world_transition_scene_targets)
        if (std::ranges::find(scene_targets, target) == scene_targets.end())
            destroy_target(target, counters.native_scene_target_retirements);
    m_world_transition_world_targets = world_targets;
    m_world_transition_scene_targets = scene_targets;
    m_world_transition_surface_diagnostics = counters;
    m_world_transition_world_width = world_width;
    m_world_transition_world_height = world_height;
    m_world_transition_world_policy = world_policy;
    m_world_transition_scene_width = scene_width;
    m_world_transition_scene_height = scene_height;
    m_world_transition_scene_count = required_scene_count;
    m_world_transition_scene_mode = mode;
    m_world_transition_surface_diagnostics.active_world_targets = 2;
    m_world_transition_surface_diagnostics.active_native_scene_targets = required_scene_count;
    m_world_transition_surface_diagnostics.peak_native_scene_targets =
        std::max(m_world_transition_surface_diagnostics.peak_native_scene_targets,
                 static_cast<std::uint32_t>(required_scene_count));

    if (!bind_passes)
        return true;

    const auto configure_world = [&](bgfx::ViewId background, bgfx::ViewId content,
                                     RenderSurface target) {
        (void)target;
        bgfx::setViewRect(background, 0, 0, world_width, world_height);
        bgfx::setViewRect(content, 0, 0, world_width, world_height);
        bgfx::setViewClear(background, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x20242cff, 1.0f, 0);
        touch_spatial_view(background);
        touch_spatial_view(content);
    };
    configure_world(ViewWorldSourceBackground, ViewWorldSourceContent,
                    m_world_transition_world_targets[0]);
    configure_world(ViewWorldTargetBackground, ViewWorldTargetContent,
                    m_world_transition_world_targets[1]);

    const auto configure_scene = [&](WorldCompositionPass pass) {
        if (!transition_mode_uses_pass(mode, pass))
            return;
        const auto view = transition_scene_composite_view(pass);
        bgfx::setViewRect(view, 0, 0, scene_width, scene_height);
        bgfx::setViewClear(view, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x20242cff, 1.0f, 0);
        touch_spatial_view(view);
    };
    configure_scene(WorldCompositionPass::Source);
    configure_scene(WorldCompositionPass::Target);

    SDL_LogDebug(
        SDL_LOG_CATEGORY_APPLICATION,
        "[renderer] transition surfaces mode=%s world=%ux%u x2 native=%ux%u x%u "
        "alloc=%llu/%llu reuse=%llu/%llu retire=%llu/%llu peak-native=%u",
        transition_scene_mode_name(mode), world_width, world_height, scene_width, scene_height,
        required_scene_count,
        static_cast<unsigned long long>(
            m_world_transition_surface_diagnostics.world_target_allocations),
        static_cast<unsigned long long>(
            m_world_transition_surface_diagnostics.native_scene_target_allocations),
        static_cast<unsigned long long>(m_world_transition_surface_diagnostics.world_target_reuses),
        static_cast<unsigned long long>(
            m_world_transition_surface_diagnostics.native_scene_target_reuses),
        static_cast<unsigned long long>(
            m_world_transition_surface_diagnostics.world_target_retirements),
        static_cast<unsigned long long>(
            m_world_transition_surface_diagnostics.native_scene_target_retirements),
        m_world_transition_surface_diagnostics.peak_native_scene_targets);
    return true;
}

void WorldComposition::composite_world_surface_to_transition_scene(WorldCompositionPass pass)
{
    if (!m_initialized || !transition_mode_uses_pass(m_world_transition_scene_mode, pass))
        return;
    const auto world_index = transition_world_target_index(pass);
    const std::uint16_t texture = sample_surface(m_world_transition_world_targets[world_index],
                                                 transition_scene_composite_view(pass));
    if (!bgfx::isValid(bgfx::TextureHandle{texture}))
        return;
    QuadCommand command;
    command.rect = {0.0f, 0.0f, static_cast<float>(reference_width()),
                    static_cast<float>(reference_height())};
    command.texture = Texture{texture};
    command.texture_sampler = MaterialTextureSampler::ClampLinear;
    command.uv = RenderHost::surface_uv();
    command.color = {1.0f, 1.0f, 1.0f, 1.0f};
    m_geometry.submit_premultiplied_quad(command, transition_scene_composite_view(pass), true);
}

void WorldComposition::composite_world_transition_scene(WorldCompositionPass pass, float opacity)
{
    if (!m_initialized || !transition_mode_uses_pass(m_world_transition_scene_mode, pass))
        return;
    const auto scene_index = transition_scene_target_index(m_world_transition_scene_mode, pass);
    const auto view = pass == WorldCompositionPass::Source ? ViewWorldTransitionSourceComposite
                                                           : ViewWorldTransitionTargetComposite;
    const std::uint16_t texture =
        sample_surface(m_world_transition_scene_targets[scene_index], view);
    if (!bgfx::isValid(bgfx::TextureHandle{texture}))
        return;
    QuadCommand command;
    command.rect = {0.0f, 0.0f, static_cast<float>(reference_width()),
                    static_cast<float>(reference_height())};
    command.texture = Texture{texture};
    command.texture_sampler = MaterialTextureSampler::ClampLinear;
    command.uv = RenderHost::surface_uv();
    command.color = {1.0f, 1.0f, 1.0f, std::clamp(opacity, 0.0f, 1.0f)};
    m_geometry.submit_premultiplied_quad(command,
                                         pass == WorldCompositionPass::Source
                                             ? ViewWorldTransitionSourceComposite
                                             : ViewWorldTransitionTargetComposite,
                                         true);
}

bool WorldComposition::composite_world_transition_material(const MaterialId& material,
                                                           float progress)
{
    if (!m_initialized || m_world_transition_scene_mode != WorldTransitionSceneMode::Dual)
        return false;
    QuadCommand command;
    command.material = material;
    command.rect = {0.0f, 0.0f, static_cast<float>(reference_width()),
                    static_cast<float>(reference_height())};
    command.uv = RenderHost::surface_uv();
    command.color = {1.0f, 1.0f, 1.0f, 1.0f};
    return m_geometry.submit_transition_quad(command, ViewWorldTransitionTargetComposite,
                                             m_world_transition_scene_targets[0],
                                             m_world_transition_scene_targets[1], progress);
}

std::uint16_t WorldComposition::world_transition_framebuffer(WorldCompositionPass pass) const
{
    if (!transition_mode_uses_pass(m_world_transition_scene_mode, pass))
        return UINT16_MAX;
    const auto scene_index = transition_scene_target_index(m_world_transition_scene_mode, pass);
    if (scene_index >= m_world_transition_scene_count)
        return UINT16_MAX;
    return surface_framebuffer(m_world_transition_scene_targets[scene_index]);
}

void WorldComposition::destroy_ordinary_world_surface()
{
    release_surface(m_world_color_target);
    m_world_color_width = 0;
    m_world_color_height = 0;
    m_world_color_policy = WorldRasterPolicy::Capped;
}

void WorldComposition::destroy_world_transition_surfaces()
{
    std::uint32_t retired_world = 0;
    std::uint32_t retired_scene = 0;
    const auto destroy_target = [this](RenderSurface& target) { return release_surface(target); };
    for (auto& target : m_world_transition_world_targets) {
        if (destroy_target(target))
            ++retired_world;
    }
    for (auto& target : m_world_transition_scene_targets) {
        if (destroy_target(target))
            ++retired_scene;
    }
    m_world_transition_surface_diagnostics.world_target_retirements += retired_world;
    m_world_transition_surface_diagnostics.native_scene_target_retirements += retired_scene;
    m_world_transition_surface_diagnostics.active_world_targets = 0;
    m_world_transition_surface_diagnostics.active_native_scene_targets = 0;
    m_world_transition_world_width = 0;
    m_world_transition_world_height = 0;
    m_world_transition_scene_width = 0;
    m_world_transition_scene_height = 0;
    m_world_transition_world_policy = WorldRasterPolicy::Capped;
    m_world_transition_scene_count = 0;
    m_world_transition_scene_mode = WorldTransitionSceneMode::SourceOnly;
    if (retired_world != 0 || retired_scene != 0) {
        SDL_Log("[renderer] retired transition targets world=%u native=%u cumulative=%llu/%llu",
                retired_world, retired_scene,
                static_cast<unsigned long long>(
                    m_world_transition_surface_diagnostics.world_target_retirements),
                static_cast<unsigned long long>(
                    m_world_transition_surface_diagnostics.native_scene_target_retirements));
    }
}

void WorldComposition::retire_world_transition_surfaces() { destroy_world_transition_surfaces(); }

void WorldComposition::shutdown()
{
    destroy_world_transition_surfaces();
    destroy_postprocess_surface();
    destroy_ordinary_world_surface();
}

} // namespace noveltea::bgfx_backend
