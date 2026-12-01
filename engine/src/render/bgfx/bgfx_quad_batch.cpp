#include "noveltea/renderer.hpp"

#include "bgfx_renderer_internal.hpp"
#include "render/bgfx/render_host.hpp"
#include "render/bgfx/bgfx_material_binder.hpp"
#include "render/bgfx/bgfx_shader_loader.hpp"
#include "render/bgfx/bgfx_shader_program_cache.hpp"
#include "render/bgfx/bgfx_typed_asset_loader.hpp"

#include <SDL3/SDL_log.h>
#include <bgfx/bgfx.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace noveltea {

using namespace bgfx_backend;

namespace {

void make_pixel_ortho(float* out, float width, float height)
{
    std::memset(out, 0, sizeof(float) * 16);
    out[0] = 2.0f / width;
    out[5] = -2.0f / height;
    out[10] = 1.0f;
    out[12] = -1.0f;
    out[13] = 1.0f;
    out[15] = 1.0f;
}

struct QuadVertex {
    float x, y;
    float u, v;
    float r, g, b, a;
};

bgfx::ViewId game_layer_view_id(GameLayer layer)
{
    switch (layer) {
    case GameLayer::Background:
        return ViewGameLayerBackground;
    case GameLayer::Main:
        return ViewGameLayerMain;
    case GameLayer::Foreground:
        return ViewGameLayerForeground;
    case GameLayer::UIOverlay:
        return ViewGameLayerUIOverlay;
    default:
        return ViewGameLayerMain;
    }
}

void write_quad_vertices(const QuadCommand& command, float opacity, QuadVertex* vertices)
{
    const float x = command.rect.x;
    const float y = command.rect.y;
    const float w = command.rect.width;
    const float h = command.rect.height;
    const float u0 = command.uv.x;
    const float v0 = command.uv.y;
    const float u1 = command.uv.x + command.uv.width;
    const float v1 = command.uv.y + command.uv.height;
    const Color color = command.color;
    const float alpha = color.a * opacity;
    vertices[0] = {x, y, u0, v0, color.r, color.g, color.b, alpha};
    vertices[1] = {x + w, y, u1, v0, color.r, color.g, color.b, alpha};
    vertices[2] = {x + w, y + h, u1, v1, color.r, color.g, color.b, alpha};
    vertices[3] = {x, y + h, u0, v1, color.r, color.g, color.b, alpha};
    if (command.rotation_degrees != 0.0f) {
        constexpr float degrees_to_radians = 0.017453292519943295769f;
        const float radians = command.rotation_degrees * degrees_to_radians;
        const float sine = std::sin(radians);
        const float cosine = std::cos(radians);
        for (std::size_t i = 0; i < 4; ++i) {
            auto& vertex = vertices[i];
            const float local_x = vertex.x - command.rotation_origin.x;
            const float local_y = vertex.y - command.rotation_origin.y;
            vertex.x = command.rotation_origin.x + local_x * cosine - local_y * sine;
            vertex.y = command.rotation_origin.y + local_x * sine + local_y * cosine;
        }
    }
}

bgfx::VertexLayout quad_vertex_layout()
{
    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::Position, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Float)
        .end();
    return layout;
}

bool set_quad_buffers(const QuadCommand& command)
{
    constexpr uint16_t indices[] = {0, 1, 2, 0, 2, 3};
    const auto layout = quad_vertex_layout();
    bgfx::TransientVertexBuffer tvb;
    bgfx::TransientIndexBuffer tib;
    if (!RenderPassContext::allocate_transient(layout, 4, 6, tvb, tib)) {
        return false;
    }
    QuadVertex vertices[4];
    write_quad_vertices(command, 1.0f, vertices);
    std::memcpy(tvb.data, vertices, sizeof(vertices));
    std::memcpy(tib.data, indices, sizeof(indices));

    RenderPassContext::bind_transient(tvb, tib);
    return true;
}

struct QuadRunKey {
    bgfx::ViewId view = 0;
    uint16_t texture = UINT16_MAX;
    MaterialTextureSampler sampler = MaterialTextureSampler::ClampLinear;
    bool operator==(const QuadRunKey&) const = default;
};

// A single indexed submission preserves the order of translucent quads within a compatible run.
// Different views, textures, samplers, or specialized shaders are strict ordering barriers.
bool submit_default_quad_run(const RenderHost& host, std::span<const QuadCommand> run,
                             QuadRunKey key, float opacity, std::optional<RasterScissor> scissor,
                             uint16_t sampler_uniform, uint16_t quad_program)
{
    const auto layout = quad_vertex_layout();
    bgfx::TransientVertexBuffer tvb;
    bgfx::TransientIndexBuffer tib;
    const auto quad_count = static_cast<uint32_t>(run.size());
    if (!RenderPassContext::allocate_transient(layout, quad_count * 4, quad_count * 6, tvb, tib))
        return false;
    constexpr uint16_t pattern[] = {0, 1, 2, 0, 2, 3};
    for (uint32_t i = 0; i < quad_count; ++i) {
        QuadVertex vertices[4];
        write_quad_vertices(run[i], opacity, vertices);
        std::memcpy(tvb.data + i * sizeof(vertices), vertices, sizeof(vertices));
        const auto offset = static_cast<uint16_t>(i * 4);
        uint16_t indices[6];
        for (uint32_t j = 0; j < 6; ++j)
            indices[j] = static_cast<uint16_t>(offset + pattern[j]);
        std::memcpy(tib.data + i * sizeof(indices), indices, sizeof(indices));
    }
    RenderPassContext::bind_transient(tvb, tib);
    bgfx::setTexture(0, bgfx::UniformHandle{sampler_uniform}, bgfx::TextureHandle{key.texture},
                     bgfx_backend::bgfx_sampler_flags(key.sampler));
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                   BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));
    if (scissor) {
        bgfx::setScissor(static_cast<uint16_t>(scissor->x), static_cast<uint16_t>(scissor->y),
                         static_cast<uint16_t>(scissor->width),
                         static_cast<uint16_t>(scissor->height));
    } else {
        bgfx::setScissor(UINT16_MAX);
    }
    host.pass(key.view).submit(bgfx::ProgramHandle{quad_program});
    return true;
}

// 2048 quads stay well below the 16-bit indexed-vertex limit. Transient allocation failures
// are recovered by progressively smaller chunks, falling back to the original one-quad path.
template<class GetView, class SubmitSingle, class RecordRun>
void submit_ordered_quads(const RenderHost& host, const QuadBatch& batch, float opacity,
                          GetView get_view, SubmitSingle submit_single, RecordRun record_run,
                          std::optional<RasterScissor> scissor, uint16_t fallback_texture,
                          uint16_t sampler_uniform, uint16_t quad_program)
{
    const auto& commands = batch.commands();
    constexpr std::size_t max_quads = 2048;
    std::size_t i = 0;
    while (i < commands.size()) {
        const auto& command = commands[i];
        if (command.material.valid() || command.video_alpha_mask || command.video_alpha_required) {
            submit_single(command, get_view(command));
            ++i;
            continue;
        }
        const auto handle = bgfx::TextureHandle{command.texture.handle};
        const bool textured = command.texture.valid() && bgfx::isValid(handle);
        const QuadRunKey key{.view = get_view(command),
                             .texture = textured ? handle.idx : fallback_texture,
                             .sampler = textured ? command.texture_sampler
                                                 : MaterialTextureSampler::ClampLinear};
        std::size_t end = i + 1;
        while (end < commands.size() && end - i < max_quads) {
            const auto& next = commands[end];
            if (next.material.valid() || next.video_alpha_mask || next.video_alpha_required)
                break;
            const auto next_handle = bgfx::TextureHandle{next.texture.handle};
            const bool next_textured = next.texture.valid() && bgfx::isValid(next_handle);
            const QuadRunKey next_key{.view = get_view(next),
                                      .texture = next_textured ? next_handle.idx : fallback_texture,
                                      .sampler = next_textured
                                                     ? next.texture_sampler
                                                     : MaterialTextureSampler::ClampLinear};
            if (!(key == next_key))
                break;
            ++end;
        }
        while (i < end) {
            std::size_t chunk = end - i;
            while (chunk > 1 &&
                   !submit_default_quad_run(host, std::span(commands).subspan(i, chunk), key,
                                            opacity, scissor, sampler_uniform, quad_program))
                chunk /= 2;
            if (chunk == 1) {
                // A compatible singleton follows the same specialized code path as before.
                submit_single(commands[i], key.view);
            } else
                record_run(key.view, static_cast<std::uint32_t>(chunk - 1));
            i += chunk;
        }
    }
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

void Renderer::draw_2d(const QuadBatch& batch)
{
    if (!m_initialized || !bgfx::isValid(bgfx::ProgramHandle{m_quad_program})) {
        return;
    }

    const auto scissor =
        current_scissor().active ? std::optional{current_ui_raster_scissor()} : std::nullopt;
    submit_ordered_quads(
        *m_render_host, batch, 1.0f,
        [](const QuadCommand& command) { return game_layer_view_id(command.layer); },
        [this](const QuadCommand& command, bgfx::ViewId view) { submit_quad(command, view, 1.0f); },
        [this](bgfx::ViewId view, std::uint32_t merged) {
            record_spatial_view(view);
            m_spatial_counters.merged_quads += merged;
        },
        scissor, m_white_texture, m_sampler, m_quad_program);
}

void Renderer::draw_world_2d(const QuadBatch& batch, WorldCompositionPass pass, float opacity)
{
    if (!m_initialized || !bgfx::isValid(bgfx::ProgramHandle{m_quad_program}))
        return;
    opacity = std::clamp(opacity, 0.0f, 1.0f);
    const auto view_for = [pass](const QuadCommand& command) -> bgfx::ViewId {
        switch (pass) {
        case WorldCompositionPass::Ordinary:
            if (command.layer == GameLayer::Background)
                return ViewWorldTargetBackground;
            if (command.layer == GameLayer::Foreground)
                return ViewWorldNativeOverlay;
            return ViewWorldTargetContent;
        case WorldCompositionPass::Source:
            return command.layer == GameLayer::Background ? ViewWorldSourceBackground
                                                          : ViewWorldSourceContent;
        case WorldCompositionPass::Target:
            return command.layer == GameLayer::Background ? ViewWorldTargetBackground
                                                          : ViewWorldTargetContent;
        case WorldCompositionPass::GameUiUnderlay:
            return ViewGameUiUnderlay;
        }
        return ViewWorldTargetContent;
    };
    const auto scissor =
        current_scissor().active ? std::optional{current_ui_raster_scissor()} : std::nullopt;
    submit_ordered_quads(
        *m_render_host, batch, opacity, view_for,
        [this, opacity](const QuadCommand& command, bgfx::ViewId view) {
            submit_quad(command, view, opacity);
        },
        [this](bgfx::ViewId view, std::uint32_t merged) {
            record_spatial_view(view);
            m_spatial_counters.merged_quads += merged;
        },
        scissor, m_white_texture, m_sampler, m_quad_program);
}

void Renderer::draw_world_overlay_2d(const QuadBatch& batch, std::uint16_t view, float opacity)
{
    if (!m_initialized)
        return;
    float ortho[16]{};
    ortho[0] = 2.0f / static_cast<float>(reference_width());
    ortho[5] = -2.0f / static_cast<float>(reference_height());
    ortho[10] = 1.0f;
    ortho[12] = -1.0f;
    ortho[13] = 1.0f;
    ortho[15] = 1.0f;
    bgfx::setViewTransform(view, nullptr, ortho);
    const auto scissor =
        current_scissor().active ? std::optional{current_ui_raster_scissor()} : std::nullopt;
    submit_ordered_quads(
        *m_render_host, batch, opacity, [view](const QuadCommand&) { return view; },
        [this, opacity](const QuadCommand& command, bgfx::ViewId target_view) {
            submit_quad(command, target_view, opacity);
        },
        [this](bgfx::ViewId target_view, std::uint32_t merged) {
            record_spatial_view(target_view);
            m_spatial_counters.merged_quads += merged;
        },
        scissor, m_white_texture, m_sampler, m_quad_program);
}

bool Renderer::prepare_ordinary_world_surface()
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
    configure_ordinary_world_surface();
    return true;
}

bool Renderer::allocate_surface(RenderSurface& surface, std::uint16_t width, std::uint16_t height)
{
    const auto result = m_render_host->create_color_surface({width, height});
    if (!result) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[renderer] %s: %s", result.error().code.c_str(),
                     result.error().message.c_str());
        return false;
    }
    surface = result.value();
    ++m_spatial_counters.color_target_allocations;
    return true;
}

bool Renderer::release_surface(RenderSurface& surface)
{
    const bool released = m_render_host->release_surface(surface);
    surface = {};
    return released;
}

bool Renderer::valid_surface(RenderSurface surface) const { return m_render_host->live(surface); }

std::uint16_t Renderer::surface_texture(RenderSurface surface) const
{
    return m_render_host->texture_index(surface);
}

std::uint16_t Renderer::surface_framebuffer(RenderSurface surface) const
{
    return m_render_host->framebuffer_index(surface);
}

bool Renderer::declare_surface_producer(RenderSurface surface, std::uint16_t final_view)
{
    const auto result = m_render_host->declare_producer(surface, final_view);
    if (!result)
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[renderer] %s: %s", result.error().code.c_str(),
                     result.error().message.c_str());
    return static_cast<bool>(result);
}

std::uint16_t Renderer::sample_surface(RenderSurface surface, std::uint16_t view,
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

void Renderer::configure_ordinary_world_surface()
{
    if (!valid_surface(m_world_color_target))
        return;
    const auto framebuffer = bgfx::FrameBufferHandle{surface_framebuffer(m_world_color_target)};
    for (const auto view : {ViewWorldTargetBackground, ViewWorldTargetContent}) {
        bgfx::setViewFrameBuffer(view, framebuffer);
        bgfx::setViewRect(view, 0, 0, m_world_color_width, m_world_color_height);
    }
    bgfx::setViewClear(ViewWorldTargetBackground, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x20242cff,
                       1.0f, 0);
    touch_spatial_view(ViewWorldTargetBackground);
    touch_spatial_view(ViewWorldTargetContent);
}

void Renderer::composite_ordinary_world_surface()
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
    if (const auto* caps = bgfx::getCaps(); caps && caps->originBottomLeft)
        command.uv = {0.0f, 1.0f, 1.0f, -1.0f};
    command.color = {1.0f, 1.0f, 1.0f, 1.0f};
    submit_premultiplied_quad(command, ViewWorldOrdinaryComposite, true);
}

void Renderer::set_postprocess_material(std::optional<MaterialId> material, PostprocessScope scope)
{
    if (m_postprocess_material == material && m_postprocess_material_scope == scope)
        return;
    m_postprocess_material = std::move(material);
    m_postprocess_material_scope = scope;
    m_active_postprocess_scope.reset();
    if (!m_postprocess_material)
        destroy_postprocess_surface();
}

void Renderer::set_runtime_postprocess_stack(std::vector<RuntimePostprocessPass> passes)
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

void Renderer::set_runtime_material_times(float gameplay_seconds, float unscaled_seconds,
                                          float camera_zoom) noexcept
{
    m_runtime_gameplay_seconds = std::max(gameplay_seconds, 0.0f);
    m_runtime_unscaled_seconds = std::max(unscaled_seconds, 0.0f);
    m_runtime_camera_zoom = std::isfinite(camera_zoom) && camera_zoom > 0.0f ? camera_zoom : 1.0f;
}

bool Renderer::prepare_postprocess_surface(bool full_world_transition)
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

    bool producers_valid = true;
    if (world_count)
        producers_valid &=
            declare_surface_producer(m_postprocess_scene_targets[0], ViewGameTransition);
    if (full_count)
        producers_valid &=
            declare_surface_producer(m_postprocess_scene_targets[1], ViewTransitionUiEnd);
    for (std::size_t index = 0; index < m_postprocess_intermediate_targets.size(); ++index) {
        if (needs_intermediate(index)) {
            const auto view = index < 3 ? ViewWorldPostprocessBegin + index
                                        : ViewFullGamePostprocessBegin + index - 3;
            producers_valid &= declare_surface_producer(m_postprocess_intermediate_targets[index],
                                                        static_cast<std::uint16_t>(view));
        }
    }
    if (!producers_valid) {
        destroy_postprocess_surface();
        return false;
    }
    const auto capture_target =
        world_count ? m_postprocess_scene_targets[0] : m_postprocess_scene_targets[1];
    const auto framebuffer = bgfx::FrameBufferHandle{surface_framebuffer(capture_target)};
    bgfx::setViewFrameBuffer(ViewPostprocessSceneClear, framebuffer);
    bgfx::setViewRect(ViewPostprocessSceneClear, 0, 0, width, height);
    bgfx::setViewClear(ViewPostprocessSceneClear, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x20242cff,
                       1.0f, 0);
    touch_spatial_view(ViewPostprocessSceneClear);

    const auto route_to_capture = [&](bgfx::ViewId view) {
        bgfx::setViewFrameBuffer(view, framebuffer);
        bgfx::setViewRect(view, 0, 0, width, height);
    };
    if (full_world_transition) {
        route_to_capture(ViewWorldTransitionSourceComposite);
        route_to_capture(ViewWorldTransitionTargetComposite);
        route_to_capture(ViewGameTransition);
    } else {
        route_to_capture(ViewWorldOrdinaryComposite);
        route_to_capture(ViewWorldNativeOverlay);
    }

    if (full_count) {
        const auto full_framebuffer =
            bgfx::FrameBufferHandle{surface_framebuffer(m_postprocess_scene_targets[1])};
        for (const auto view : {ViewGameUiUnderlay, ViewActiveText}) {
            bgfx::setViewFrameBuffer(view, full_framebuffer);
            bgfx::setViewRect(view, 0, 0, width, height);
        }
    }

    m_active_postprocess_scope =
        full_count ? PostprocessScope::FullGameViewport : PostprocessScope::World;
    m_postprocess_surface_diagnostics.active = true;
    return true;
}

void Renderer::composite_postprocess_surface(PostprocessScope scope)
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
    const auto final_framebuffer =
        m_active_screenshot_capture
            ? bgfx::FrameBufferHandle{surface_framebuffer(m_screenshot_scene_target)}
            : bgfx::FrameBufferHandle{UINT16_MAX};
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
        if (const auto* caps = bgfx::getCaps(); caps && caps->originBottomLeft)
            command.uv = {0.0f, 1.0f, 1.0f, -1.0f};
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
        bgfx::FrameBufferHandle output = BGFX_INVALID_HANDLE;
        std::optional<RenderSurface> output_surface;
        bool local_output = false;
        if (!last) {
            const auto& target = m_postprocess_intermediate_targets[scope_index * 3 + index];
            output = bgfx::FrameBufferHandle{surface_framebuffer(target)};
            output_surface = target;
            local_output = true;
        } else if (scope == PostprocessScope::World && full_scope_present) {
            const auto& target = m_postprocess_scene_targets[1];
            output = bgfx::FrameBufferHandle{surface_framebuffer(target)};
            output_surface = target;
            local_output = true;
        } else {
            output = final_framebuffer;
            if (m_active_screenshot_capture)
                output_surface = m_screenshot_scene_target;
        }
        command.texture = Texture{sample_surface(input_surface, view, output_surface)};
        if (!command.texture.valid())
            return;
        bgfx::setViewFrameBuffer(view, output);
        if (local_output)
            bgfx::setViewRect(view, 0, 0, m_postprocess_scene_width, m_postprocess_scene_height);
        if (!submit_postprocess_quad(command, view))
            submit_copy_quad(command, view);
        if (output_surface)
            input_surface = *output_surface;
    }
}

void Renderer::composite_postprocess_surface()
{
    if (m_active_postprocess_scope)
        composite_postprocess_surface(*m_active_postprocess_scope);
}

void Renderer::destroy_postprocess_surface()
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

void Renderer::retire_postprocess_surface() { destroy_postprocess_surface(); }

bool Renderer::prepare_screenshot_capture_surfaces(const RendererScreenshotRequest& request)
{
    if (!m_initialized || !screenshot_rgba8_byte_size(request.width, request.height))
        return false;
    const auto* caps = bgfx::getCaps();
    if (caps == nullptr ||
        !bgfx::isTextureValid(0, false, 1, bgfx::TextureFormat::RGBA8,
                              BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK) ||
        request.width > caps->limits.maxTextureSize || request.height > caps->limits.maxTextureSize)
        return false;

    const auto scene_width_value = static_cast<std::uint32_t>(std::max(ui_raster_width(), 1));
    const auto scene_height_value = static_cast<std::uint32_t>(std::max(ui_raster_height(), 1));
    if (!screenshot_rgba8_byte_size(scene_width_value, scene_height_value) ||
        scene_width_value > caps->limits.maxTextureSize ||
        scene_height_value > caps->limits.maxTextureSize)
        return false;

    const auto scene_width = static_cast<std::uint16_t>(scene_width_value);
    const auto scene_height = static_cast<std::uint16_t>(scene_height_value);
    const auto output_width = static_cast<std::uint16_t>(request.width);
    const auto output_height = static_cast<std::uint16_t>(request.height);
    const auto valid_target = [this](RenderSurface target) { return valid_surface(target); };
    const bool reusable =
        valid_target(m_screenshot_scene_target) && valid_target(m_screenshot_output_target) &&
        bgfx::isValid(bgfx::TextureHandle{m_screenshot_readback_texture}) &&
        m_screenshot_scene_width == scene_width && m_screenshot_scene_height == scene_height &&
        m_screenshot_output_width == output_width && m_screenshot_output_height == output_height;
    if (reusable)
        return true;

    destroy_screenshot_capture_surfaces();
    if (!allocate_surface(m_screenshot_scene_target, scene_width, scene_height) ||
        !allocate_surface(m_screenshot_output_target, output_width, output_height)) {
        destroy_screenshot_capture_surfaces();
        return false;
    }
    const auto readback =
        bgfx::createTexture2D(output_width, output_height, false, 1, bgfx::TextureFormat::RGBA8,
                              BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
    if (!bgfx::isValid(readback)) {
        destroy_screenshot_capture_surfaces();
        return false;
    }
    m_screenshot_readback_texture = readback.idx;
    m_screenshot_scene_width = scene_width;
    m_screenshot_scene_height = scene_height;
    m_screenshot_output_width = output_width;
    m_screenshot_output_height = output_height;
    return true;
}

void Renderer::destroy_screenshot_capture_surfaces()
{
    release_surface(m_screenshot_scene_target);
    release_surface(m_screenshot_output_target);
    if (bgfx::isValid(bgfx::TextureHandle{m_screenshot_readback_texture}))
        bgfx::destroy(bgfx::TextureHandle{m_screenshot_readback_texture});
    m_screenshot_readback_texture = UINT16_MAX;
    m_screenshot_readback_pixels.clear();
    m_screenshot_readback_ready_frame = 0;
    m_screenshot_scene_width = 0;
    m_screenshot_scene_height = 0;
    m_screenshot_output_width = 0;
    m_screenshot_output_height = 0;
}

void Renderer::finalize_screenshot_capture()
{
    if (!m_active_screenshot_capture)
        return;
    const auto request = *m_active_screenshot_capture;
    const bool valid_scene =
        bgfx::isValid(bgfx::TextureHandle{surface_texture(m_screenshot_scene_target)}) &&
        bgfx::isValid(bgfx::FrameBufferHandle{surface_framebuffer(m_screenshot_scene_target)});
    const bool valid_output =
        bgfx::isValid(bgfx::TextureHandle{surface_texture(m_screenshot_output_target)}) &&
        bgfx::isValid(bgfx::FrameBufferHandle{surface_framebuffer(m_screenshot_output_target)});
    const bool valid_readback = bgfx::isValid(bgfx::TextureHandle{m_screenshot_readback_texture});
    if (!valid_scene || !valid_output || !valid_readback) {
        m_active_screenshot_capture.reset();
        return;
    }

    const auto& host = m_presentation.host;
    const auto& viewport = m_presentation.viewport.host_framebuffer_rect;
    const auto present_view = static_cast<bgfx::ViewId>(ViewScreenshotPresent);
    bgfx::setViewFrameBuffer(present_view, BGFX_INVALID_HANDLE);
    bgfx::setViewMode(present_view, bgfx::ViewMode::Sequential);
    bgfx::setViewRect(present_view, 0, 0, static_cast<std::uint16_t>(host.framebuffer_size.width),
                      static_cast<std::uint16_t>(host.framebuffer_size.height));
    bgfx::setViewClear(present_view, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, m_bar_color_rgba, 1.0f,
                       0);
    float present_ortho[16];
    make_pixel_ortho(present_ortho, static_cast<float>(host.framebuffer_size.width),
                     static_cast<float>(host.framebuffer_size.height));
    bgfx::setViewTransform(present_view, nullptr, present_ortho);
    touch_spatial_view(present_view);

    QuadCommand present;
    present.rect = {static_cast<float>(viewport.x), static_cast<float>(viewport.y),
                    static_cast<float>(viewport.width), static_cast<float>(viewport.height)};
    present.texture = Texture{sample_surface(m_screenshot_scene_target, present_view)};
    if (!present.texture.valid()) {
        m_active_screenshot_capture.reset();
        return;
    }
    present.texture_sampler = MaterialTextureSampler::ClampLinear;
    if (const auto* caps = bgfx::getCaps(); caps && caps->originBottomLeft)
        present.uv = {0.0f, 1.0f, 1.0f, -1.0f};
    present.color = {1.0f, 1.0f, 1.0f, 1.0f};
    submit_copy_quad(present, present_view);

    const auto capture_view = static_cast<bgfx::ViewId>(ViewScreenshotResize);
    bgfx::setViewFrameBuffer(
        capture_view, bgfx::FrameBufferHandle{surface_framebuffer(m_screenshot_output_target)});
    bgfx::setViewMode(capture_view, bgfx::ViewMode::Sequential);
    bgfx::setViewRect(capture_view, 0, 0, m_screenshot_output_width, m_screenshot_output_height);
    bgfx::setViewClear(capture_view, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x000000ff, 1.0f, 0);
    float capture_ortho[16];
    make_pixel_ortho(capture_ortho, static_cast<float>(m_screenshot_output_width),
                     static_cast<float>(m_screenshot_output_height));
    bgfx::setViewTransform(capture_view, nullptr, capture_ortho);
    touch_spatial_view(capture_view);

    QuadCommand capture;
    capture.rect = {0.0f, 0.0f, static_cast<float>(m_screenshot_output_width),
                    static_cast<float>(m_screenshot_output_height)};
    capture.texture = Texture{
        sample_surface(m_screenshot_scene_target, capture_view, m_screenshot_output_target)};
    if (!capture.texture.valid()) {
        m_active_screenshot_capture.reset();
        return;
    }
    capture.texture_sampler = MaterialTextureSampler::ClampLinear;
    capture.uv = request.source_uv;
    if (const auto* caps = bgfx::getCaps(); caps && caps->originBottomLeft) {
        capture.uv.y = 1.0f - request.source_uv.y;
        capture.uv.height = -request.source_uv.height;
    }
    capture.color = {1.0f, 1.0f, 1.0f, 1.0f};
    submit_copy_quad(capture, capture_view);

    const auto readback_texture = bgfx::TextureHandle{m_screenshot_readback_texture};
    const auto output_texture =
        bgfx::TextureHandle{sample_surface(m_screenshot_output_target, ViewScreenshotReadback)};
    if (!bgfx::isValid(output_texture)) {
        m_active_screenshot_capture.reset();
        return;
    }
    bgfx::TextureRegion readback_region;
    readback_region.init(readback_texture, 0, 0, m_screenshot_output_width,
                         m_screenshot_output_height);
    bgfx::TextureRegion output_region;
    output_region.init(output_texture, 0, 0, m_screenshot_output_width, m_screenshot_output_height);
    bgfx::blit(static_cast<bgfx::ViewId>(ViewScreenshotReadback), readback_region, output_region);
    const auto readback_bytes =
        screenshot_rgba8_byte_size(m_screenshot_output_width, m_screenshot_output_height);
    if (!readback_bytes) {
        m_active_screenshot_capture.reset();
        return;
    }
    m_screenshot_readback_pixels.resize(*readback_bytes);
    m_screenshot_readback_ready_frame =
        bgfx::read(readback_region, m_screenshot_readback_pixels.data());
    m_outstanding_screenshot_capture = request.request_id;
    m_active_screenshot_capture.reset();
}

std::optional<PostprocessScope> Renderer::active_postprocess_scope() const noexcept
{
    return m_active_postprocess_scope;
}

std::uint16_t Renderer::postprocess_framebuffer() const noexcept
{
    return m_active_postprocess_scope ? postprocess_framebuffer(*m_active_postprocess_scope)
                                      : UINT16_MAX;
}

std::uint16_t Renderer::postprocess_framebuffer(PostprocessScope scope) const noexcept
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

bool Renderer::prepare_world_transition_surfaces(WorldTransitionSceneMode mode)
{
    if (!m_initialized)
        return false;
    const auto world_width = static_cast<std::uint16_t>(std::max(world_raster().size.width, 1));
    const auto world_height = static_cast<std::uint16_t>(std::max(world_raster().size.height, 1));
    const auto scene_width = static_cast<std::uint16_t>(std::max(ui_raster_width(), 1));
    const auto scene_height = static_cast<std::uint16_t>(std::max(ui_raster_height(), 1));
    const std::uint8_t required_scene_count = mode == WorldTransitionSceneMode::Dual ? 2u : 1u;
    const auto valid_target = [this](RenderSurface target) { return valid_surface(target); };
    const auto destroy_target = [this](RenderSurface& target, std::uint64_t& retirements) {
        if (release_surface(target))
            ++retirements;
    };

    const bool world_dimensions_changed = m_world_transition_world_width != world_width ||
                                          m_world_transition_world_height != world_height ||
                                          m_world_transition_world_policy != world_raster().policy;
    if (world_dimensions_changed) {
        for (auto& target : m_world_transition_world_targets)
            destroy_target(target, m_world_transition_surface_diagnostics.world_target_retirements);
        m_world_transition_world_width = 0;
        m_world_transition_world_height = 0;
    }

    const bool scene_dimensions_changed = m_world_transition_scene_width != scene_width ||
                                          m_world_transition_scene_height != scene_height;
    if (scene_dimensions_changed) {
        for (auto& target : m_world_transition_scene_targets)
            destroy_target(target,
                           m_world_transition_surface_diagnostics.native_scene_target_retirements);
        m_world_transition_scene_count = 0;
        m_world_transition_scene_width = 0;
        m_world_transition_scene_height = 0;
    }

    for (auto& target : m_world_transition_world_targets) {
        if (valid_target(target)) {
            ++m_world_transition_surface_diagnostics.world_target_reuses;
            continue;
        }
        if (!allocate_surface(target, world_width, world_height)) {
            destroy_world_transition_surfaces();
            return false;
        }
        ++m_world_transition_surface_diagnostics.world_target_allocations;
    }
    m_world_transition_world_width = world_width;
    m_world_transition_world_height = world_height;
    m_world_transition_world_policy = world_raster().policy;

    for (std::size_t index = 0; index < required_scene_count; ++index) {
        auto& target = m_world_transition_scene_targets[index];
        if (valid_target(target)) {
            ++m_world_transition_surface_diagnostics.native_scene_target_reuses;
            continue;
        }
        if (!allocate_surface(target, scene_width, scene_height)) {
            destroy_world_transition_surfaces();
            return false;
        }
        ++m_world_transition_surface_diagnostics.native_scene_target_allocations;
    }
    for (std::size_t index = required_scene_count; index < m_world_transition_scene_targets.size();
         ++index) {
        destroy_target(m_world_transition_scene_targets[index],
                       m_world_transition_surface_diagnostics.native_scene_target_retirements);
    }
    m_world_transition_scene_width = scene_width;
    m_world_transition_scene_height = scene_height;
    m_world_transition_scene_count = required_scene_count;
    m_world_transition_scene_mode = mode;
    m_world_transition_surface_diagnostics.active_world_targets = 2;
    m_world_transition_surface_diagnostics.active_native_scene_targets = required_scene_count;
    m_world_transition_surface_diagnostics.peak_native_scene_targets =
        std::max(m_world_transition_surface_diagnostics.peak_native_scene_targets,
                 static_cast<std::uint32_t>(required_scene_count));

    const auto configure_world = [&](bgfx::ViewId background, bgfx::ViewId content,
                                     RenderSurface target) {
        const auto framebuffer = bgfx::FrameBufferHandle{surface_framebuffer(target)};
        bgfx::setViewFrameBuffer(background, framebuffer);
        bgfx::setViewFrameBuffer(content, framebuffer);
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
    if (!declare_surface_producer(m_world_transition_world_targets[0], ViewWorldSourceContent) ||
        !declare_surface_producer(m_world_transition_world_targets[1], ViewWorldTargetContent)) {
        destroy_world_transition_surfaces();
        return false;
    }

    const auto configure_scene = [&](WorldCompositionPass pass) {
        if (!transition_mode_uses_pass(mode, pass))
            return true;
        const auto target_index = transition_scene_target_index(mode, pass);
        const auto view = transition_scene_composite_view(pass);
        if (!declare_surface_producer(m_world_transition_scene_targets[target_index],
                                      pass == WorldCompositionPass::Source
                                          ? ViewWorldSourceOverlayEnd
                                          : ViewWorldTargetOverlayEnd))
            return false;
        bgfx::setViewFrameBuffer(view, bgfx::FrameBufferHandle{surface_framebuffer(
                                           m_world_transition_scene_targets[target_index])});
        bgfx::setViewRect(view, 0, 0, scene_width, scene_height);
        bgfx::setViewClear(view, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x20242cff, 1.0f, 0);
        touch_spatial_view(view);
        return true;
    };
    if (!configure_scene(WorldCompositionPass::Source) ||
        !configure_scene(WorldCompositionPass::Target)) {
        destroy_world_transition_surfaces();
        return false;
    }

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

void Renderer::composite_world_surface_to_transition_scene(WorldCompositionPass pass)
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
    if (const auto* caps = bgfx::getCaps(); caps && caps->originBottomLeft)
        command.uv = {0.0f, 1.0f, 1.0f, -1.0f};
    command.color = {1.0f, 1.0f, 1.0f, 1.0f};
    submit_premultiplied_quad(command, transition_scene_composite_view(pass), true);
}

void Renderer::composite_world_transition_scene(WorldCompositionPass pass, float opacity)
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
    if (const auto* caps = bgfx::getCaps(); caps && caps->originBottomLeft)
        command.uv = {0.0f, 1.0f, 1.0f, -1.0f};
    command.color = {1.0f, 1.0f, 1.0f, std::clamp(opacity, 0.0f, 1.0f)};
    submit_premultiplied_quad(command,
                              pass == WorldCompositionPass::Source
                                  ? ViewWorldTransitionSourceComposite
                                  : ViewWorldTransitionTargetComposite,
                              true);
}

std::uint16_t Renderer::world_transition_framebuffer(WorldCompositionPass pass) const
{
    if (!transition_mode_uses_pass(m_world_transition_scene_mode, pass))
        return UINT16_MAX;
    const auto scene_index = transition_scene_target_index(m_world_transition_scene_mode, pass);
    if (scene_index >= m_world_transition_scene_count)
        return UINT16_MAX;
    return surface_framebuffer(m_world_transition_scene_targets[scene_index]);
}

void Renderer::draw_fullscreen_color(Color color)
{
    if (!m_initialized || !bgfx::isValid(bgfx::ProgramHandle{m_quad_program})) {
        return;
    }

    QuadCommand command;
    command.rect = {0.0f, 0.0f, static_cast<float>(reference_width()),
                    static_cast<float>(reference_height())};
    command.color = color;
    if (!set_quad_buffers(command)) {
        return;
    }

    bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, bgfx::TextureHandle{m_white_texture},
                     bgfx_backend::bgfx_sampler_flags(MaterialTextureSampler::ClampLinear));
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                   BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));
    bgfx::setScissor(UINT16_MAX);
    record_spatial_view(ViewGameTransition);
    m_render_host->pass(ViewGameTransition).submit(bgfx::ProgramHandle{m_quad_program});
}

void Renderer::create_2d()
{
    if (!m_assets) {
        SDL_Log("[renderer] no AssetManager for quad shader");
        return;
    }

    const BgfxShaderLoader shader_loader(*m_assets);
    m_quad_program = shader_loader.load_program(SystemShader::Quad).idx;
    m_video_alpha_program = shader_loader.load_program(SystemShader::VideoAlpha).idx;
    m_premultiplied_quad_program = shader_loader.load_program(SystemShader::PremultipliedQuad).idx;
    m_hotspot_alpha_program = shader_loader.load_program(SystemShader::HotspotAlpha).idx;
    m_hotspot_custom_program = shader_loader.load_program(SystemShader::HotspotCustom).idx;
    if (!bgfx::isValid(bgfx::ProgramHandle{m_hotspot_alpha_program}) ||
        !bgfx::isValid(bgfx::ProgramHandle{m_hotspot_custom_program})) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "[renderer] built-in hotspot overlay programs are unavailable");
    }
    if (!bgfx::isValid(bgfx::ProgramHandle{m_quad_program}) ||
        !bgfx::isValid(bgfx::ProgramHandle{m_premultiplied_quad_program})) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "[renderer] built-in quad composition programs are unavailable");
        return;
    }
    m_sampler = bgfx::createUniform("s_texColor", bgfx::UniformType::Sampler).idx;
    m_video_alpha_sampler = bgfx::createUniform("s_videoAlpha", bgfx::UniformType::Sampler).idx;

    constexpr uint32_t white_pixel = 0xffffffff;
    m_white_texture = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8,
                                            BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
                                            bgfx::copy(&white_pixel, sizeof(white_pixel)))
                          .idx;

    constexpr uint32_t pixels[16] = {
        0xffffffff, 0xff3b82f6, 0xffffffff, 0xff3b82f6, 0xff3b82f6, 0xffffffff,
        0xff3b82f6, 0xffffffff, 0xffffffff, 0xff3b82f6, 0xffffffff, 0xff3b82f6,
        0xff3b82f6, 0xffffffff, 0xff3b82f6, 0xffffffff,
    };
    m_checker_texture = bgfx::createTexture2D(4, 4, false, 1, bgfx::TextureFormat::RGBA8,
                                              BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
                                              bgfx::copy(pixels, sizeof(pixels)))
                            .idx;

    m_texture_status = "procedural checker";

    m_render_host->shader_program_cache = std::make_unique<BgfxShaderProgramCache>(*m_assets);
    m_render_host->typed_asset_loader = std::make_unique<BgfxTypedAssetLoader>(*m_assets);
    m_render_host->typed_asset_loader->set_fallback_texture(bgfx::TextureHandle{m_checker_texture});
    m_render_host->typed_asset_loader->set_shader_material_project(m_shader_materials);
    m_assets->bind_texture_loader(m_render_host->typed_asset_loader.get());
    m_assets->bind_hotspot_mask_loader(m_render_host->typed_asset_loader.get());
    m_assets->bind_shader_program_loader(m_render_host->typed_asset_loader.get());
    m_assets->bind_material_loader(m_render_host->typed_asset_loader.get());
    m_render_host->material_binder = std::make_unique<BgfxMaterialBinder>(
        *m_assets, *m_render_host->shader_program_cache, bgfx::TextureHandle{m_checker_texture},
        bgfx::TextureHandle{m_white_texture});
    m_render_host->material_binder->set_asset_lookup_scope(m_asset_lease_lookup_scope);
}

void Renderer::destroy_2d()
{
    if (m_assets) {
        m_assets->bind_texture_loader(nullptr);
        m_assets->bind_hotspot_mask_loader(nullptr);
        m_assets->bind_shader_program_loader(nullptr);
        m_assets->bind_material_loader(nullptr);
    }
    m_render_host->material_binder.reset();
    m_render_host->typed_asset_loader.reset();
    m_render_host->shader_program_cache.reset();
    if (bgfx::isValid(bgfx::TextureHandle{m_checker_texture}))
        bgfx::destroy(bgfx::TextureHandle{m_checker_texture});
    if (bgfx::isValid(bgfx::TextureHandle{m_white_texture}))
        bgfx::destroy(bgfx::TextureHandle{m_white_texture});
    if (bgfx::isValid(bgfx::UniformHandle{m_sampler}))
        bgfx::destroy(bgfx::UniformHandle{m_sampler});
    if (bgfx::isValid(bgfx::UniformHandle{m_video_alpha_sampler}))
        bgfx::destroy(bgfx::UniformHandle{m_video_alpha_sampler});
    if (bgfx::isValid(bgfx::ProgramHandle{m_quad_program}))
        bgfx::destroy(bgfx::ProgramHandle{m_quad_program});
    if (bgfx::isValid(bgfx::ProgramHandle{m_video_alpha_program}))
        bgfx::destroy(bgfx::ProgramHandle{m_video_alpha_program});
    if (bgfx::isValid(bgfx::ProgramHandle{m_premultiplied_quad_program}))
        bgfx::destroy(bgfx::ProgramHandle{m_premultiplied_quad_program});
    if (bgfx::isValid(bgfx::ProgramHandle{m_hotspot_alpha_program}))
        bgfx::destroy(bgfx::ProgramHandle{m_hotspot_alpha_program});
    if (bgfx::isValid(bgfx::ProgramHandle{m_hotspot_custom_program}))
        bgfx::destroy(bgfx::ProgramHandle{m_hotspot_custom_program});
    m_checker_texture = UINT16_MAX;
    m_white_texture = UINT16_MAX;
    m_sampler = UINT16_MAX;
    m_video_alpha_sampler = UINT16_MAX;
    m_quad_program = UINT16_MAX;
    m_video_alpha_program = UINT16_MAX;
    m_premultiplied_quad_program = UINT16_MAX;
    m_hotspot_alpha_program = UINT16_MAX;
    m_hotspot_custom_program = UINT16_MAX;
}

void Renderer::destroy_ordinary_world_surface()
{
    release_surface(m_world_color_target);
    m_world_color_width = 0;
    m_world_color_height = 0;
    m_world_color_policy = WorldRasterPolicy::Capped;
}

void Renderer::destroy_world_transition_surfaces()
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

void Renderer::retire_world_transition_surfaces() { destroy_world_transition_surfaces(); }

void Renderer::submit_quad(const QuadCommand& command)
{
    submit_quad(command, game_layer_view_id(command.layer), 1.0f);
}

void Renderer::submit_quad(const QuadCommand& command, std::uint16_t view, float opacity)
{
    QuadCommand adjusted = command;
    adjusted.color.a *= opacity;
    if (adjusted.video_alpha_required && !adjusted.video_alpha_mask)
        return;
    if (adjusted.material.valid()) {
        if (submit_material_quad(adjusted, view))
            return;
        // Do not discard authored Material behavior by silently substituting
        // the default transparent-video shader on an invalid Material.
        if (adjusted.video_alpha_required)
            return;
    }
    submit_default_quad(adjusted, view);
}

bool Renderer::submit_material_quad(const QuadCommand& command)
{
    return submit_material_quad(command, game_layer_view_id(command.layer));
}

bool Renderer::submit_material_quad(const QuadCommand& command, std::uint16_t view)
{
    if (!m_render_host->material_binder)
        return false;

    std::vector<ShaderProgramDiagnostic> diagnostics;
    auto inputs = m_shader_standard_inputs;
    inputs.paint_dimensions = {command.rect.width, command.rect.height};
    if (command.time_seconds)
        inputs.time_seconds = *command.time_seconds;
    inputs.hotspot_bounds = {command.hotspot_bounds.x, command.hotspot_bounds.y,
                             command.hotspot_bounds.width, command.hotspot_bounds.height};
    inputs.hotspot_hovered = command.hotspot_hovered;
    inputs.hotspot_pressed = command.hotspot_pressed;
    inputs.hotspot_image_dimensions = {command.hotspot_image_dimensions.width,
                                       command.hotspot_image_dimensions.height};
    inputs.hotspot_mask_dimensions = {command.hotspot_mask_dimensions.width,
                                      command.hotspot_mask_dimensions.height};
    const bool hotspot_overlay = command.hotspot_image_dimensions.width > 0.0f &&
                                 command.hotspot_image_dimensions.height > 0.0f;
    bgfx::TextureHandle hotspot_image = BGFX_INVALID_HANDLE;
    if (hotspot_overlay && command.texture.valid())
        hotspot_image = bgfx::TextureHandle{command.texture.handle};
    bgfx::TextureHandle hotspot_mask = BGFX_INVALID_HANDLE;
    if (command.hotspot_mask && command.hotspot_mask->valid())
        hotspot_mask = bgfx::TextureHandle{command.hotspot_mask->handle};
    const BgfxMaterialBindInputs bind_inputs{
        .role = hotspot_overlay ? ShaderRole::HotspotOverlay : ShaderRole::Engine2D,
        .quad_command = &command,
        .standard_inputs = inputs,
        .hotspot_image = hotspot_image,
        .hotspot_image_sampler = command.texture_sampler,
        .hotspot_mask = hotspot_mask,
    };

    BgfxMaterialBindResult bound;
    const auto* builtin_hotspot =
        hotspot_overlay ? find_material(m_builtin_hotspot_materials, command.material) : nullptr;
    if (builtin_hotspot != nullptr) {
        const auto program = bgfx::ProgramHandle{
            bgfx::isValid(hotspot_mask) ? m_hotspot_custom_program : m_hotspot_alpha_program};
        bound = m_render_host->material_binder->bind_system_material(
            m_builtin_hotspot_materials, command.material, program, bind_inputs, &diagnostics);
    } else {
        if (!m_shader_materials)
            return false;
        bound = m_render_host->material_binder->bind_material(*m_shader_materials, command.material,
                                                              bind_inputs, &diagnostics);
    }
    for (const auto& diagnostic : diagnostics) {
        SDL_Log("[renderer] material diagnostic: %s: %s", diagnostic.context.c_str(),
                diagnostic.message.c_str());
    }
    if (!bound.ok || !bgfx::isValid(bound.program))
        return false;

    if (!hotspot_overlay) {
        const auto mask = command.video_alpha_mask
                              ? bgfx::TextureHandle{command.video_alpha_mask->handle}
                              : bgfx::TextureHandle{m_white_texture};
        if (!bgfx::isValid(mask) || !bgfx::isValid(bgfx::UniformHandle{m_video_alpha_sampler}))
            return false;
        // System engine-2d preset shaders are precompiled and share the
        // built-in fragment program, which already knows the alpha compositor.
        // Source-compiled authored shaders are wrapped after their own main()
        // and bind the same renderer-owned sampler at reserved stage 15.
        bool system_quad = false;
        if (m_shader_materials && m_render_host->shader_program_cache) {
            const auto resolved = resolve_material_shader_program(
                *m_shader_materials, command.material,
                m_render_host->shader_program_cache->active_variant());
            if (resolved.program)
                system_quad =
                    resolved.program->fragment.path.starts_with("system:/shaders/bgfx/") &&
                    resolved.program->fragment.path.ends_with("/quad.fs.bin");
        }
        if (system_quad && command.video_alpha_mask) {
            if (!bgfx::isValid(bgfx::ProgramHandle{m_video_alpha_program}))
                return false;
            bound.program = bgfx::ProgramHandle{m_video_alpha_program};
        }
        const auto stage = system_quad ? 1u : 15u;
        bgfx::setTexture(static_cast<std::uint8_t>(stage),
                         bgfx::UniformHandle{m_video_alpha_sampler}, mask,
                         BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_MIN_POINT |
                             BGFX_SAMPLER_MAG_POINT | BGFX_SAMPLER_MIP_POINT);
    }

    (void)command.depth;
    if (!set_quad_buffers(command))
        return false;

    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                   BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));

    const auto scissor = current_scissor();
    if (scissor.active) {
        const RasterScissor raster_scissor = current_ui_raster_scissor();
        bgfx::setScissor(static_cast<std::uint16_t>(raster_scissor.x),
                         static_cast<std::uint16_t>(raster_scissor.y),
                         static_cast<std::uint16_t>(raster_scissor.width),
                         static_cast<std::uint16_t>(raster_scissor.height));
    } else {
        bgfx::setScissor(UINT16_MAX);
    }

    record_spatial_view(view);
    m_render_host->pass(view).submit(bound.program);
    return true;
}

bool Renderer::submit_postprocess_quad(const QuadCommand& command, std::uint16_t view)
{
    if (!m_shader_materials || !m_render_host->material_binder)
        return false;

    std::vector<ShaderProgramDiagnostic> diagnostics;
    auto inputs = m_shader_standard_inputs;
    inputs.paint_dimensions = {command.rect.width, command.rect.height};
    const auto bound = m_render_host->material_binder->bind_material(
        *m_shader_materials, command.material,
        BgfxMaterialBindInputs{
            .role = ShaderRole::Postprocess,
            .quad_command = &command,
            .standard_inputs = inputs,
            .postprocess_source = bgfx::TextureHandle{command.texture.handle},
        },
        &diagnostics);
    for (const auto& diagnostic : diagnostics) {
        SDL_Log("[renderer] postprocess material diagnostic: %s: %s", diagnostic.context.c_str(),
                diagnostic.message.c_str());
    }
    const auto pipeline_state = bgfx_backend::material_pipeline_state(ShaderRole::Postprocess);
    if (!bound.ok || !bgfx::isValid(bound.program) || !pipeline_state || !set_quad_buffers(command))
        return false;

    bgfx::setState(*pipeline_state);
    bgfx::setScissor(UINT16_MAX);
    record_spatial_view(view);
    m_render_host->pass(view).submit(bound.program);
    return true;
}

void Renderer::submit_default_quad(const QuadCommand& command)
{
    submit_default_quad(command, game_layer_view_id(command.layer));
}

void Renderer::submit_default_quad(const QuadCommand& command, std::uint16_t view)
{
    (void)command.depth;
    const bool masked = command.video_alpha_mask.has_value();
    if (masked && (!bgfx::isValid(bgfx::ProgramHandle{m_video_alpha_program}) ||
                   !bgfx::isValid(bgfx::UniformHandle{m_video_alpha_sampler}) ||
                   !command.video_alpha_mask->valid() ||
                   !bgfx::isValid(bgfx::TextureHandle{command.video_alpha_mask->handle})))
        return;
    if (!set_quad_buffers(command))
        return;

    const uint16_t texture = command.texture.handle;
    const bool use_texture = texture != UINT16_MAX && bgfx::isValid(bgfx::TextureHandle{texture});
    const auto texture_handle =
        use_texture ? bgfx::TextureHandle{texture} : bgfx::TextureHandle{m_white_texture};
    const auto sampler =
        use_texture ? command.texture_sampler : MaterialTextureSampler::ClampLinear;
    bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, texture_handle,
                     bgfx_backend::bgfx_sampler_flags(sampler));
    if (masked)
        bgfx::setTexture(1, bgfx::UniformHandle{m_video_alpha_sampler},
                         bgfx::TextureHandle{command.video_alpha_mask->handle},
                         BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_MIN_POINT |
                             BGFX_SAMPLER_MAG_POINT | BGFX_SAMPLER_MIP_POINT);
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                   BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));

    // Per-draw-call scissor from the current stack top.
    const auto scissor = current_scissor();
    if (scissor.active) {
        const RasterScissor raster_scissor = current_ui_raster_scissor();
        bgfx::setScissor(static_cast<std::uint16_t>(raster_scissor.x),
                         static_cast<std::uint16_t>(raster_scissor.y),
                         static_cast<std::uint16_t>(raster_scissor.width),
                         static_cast<std::uint16_t>(raster_scissor.height));
    } else {
        bgfx::setScissor(UINT16_MAX);
    }

    record_spatial_view(view);
    m_render_host->pass(view).submit(
        bgfx::ProgramHandle{masked ? m_video_alpha_program : m_quad_program});
}

void Renderer::submit_premultiplied_quad(const QuadCommand& command, std::uint16_t view, bool blend)
{
    if (!set_quad_buffers(command))
        return;

    const uint16_t texture = command.texture.handle;
    const bool use_texture = texture != UINT16_MAX && bgfx::isValid(bgfx::TextureHandle{texture});
    if (!use_texture || !bgfx::isValid(bgfx::ProgramHandle{m_premultiplied_quad_program}))
        return;

    bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, bgfx::TextureHandle{texture},
                     bgfx_backend::bgfx_sampler_flags(command.texture_sampler));
    uint64_t state = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A;
    if (blend)
        state |= BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
    bgfx::setState(state);
    bgfx::setScissor(UINT16_MAX);
    record_spatial_view(view);
    m_render_host->pass(view).submit(bgfx::ProgramHandle{m_premultiplied_quad_program});
}

void Renderer::submit_copy_quad(const QuadCommand& command, std::uint16_t view)
{
    submit_premultiplied_quad(command, view, false);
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
