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

class RetainedDirectCanvasBatch {
public:
    struct Draw {
        std::uint32_t first = 0;
        std::uint32_t count = 1;
        bgfx::ProgramHandle program = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle texture = BGFX_INVALID_HANDLE;
        MaterialTextureSampler sampler = MaterialTextureSampler::ClampLinear;
        bgfx::TextureHandle mask = BGFX_INVALID_HANDLE;
        std::optional<PreparedMaterialBindings> material;
    };
    QuadBatch commands;
    std::vector<Draw> draws;
};

class PreparedDirectCanvasBatch {
public:
    struct Draw {
        const RetainedDirectCanvasBatch::Draw* binding = nullptr;
        DirectCanvasArena::Slice geometry{};
    };
    RetainedDirectCanvasBatchLease retained;
    std::uint32_t frame = 0;
    std::vector<Draw> draws;
};

namespace {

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
    if (command.affine_corners) {
        for (std::size_t i = 0; i < 4; ++i) {
            vertices[i].x = (*command.affine_corners)[i].x;
            vertices[i].y = (*command.affine_corners)[i].y;
        }
    } else if (command.rotation_degrees != 0.0f) {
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
    if (command.grid) {
        const std::uint32_t columns = (*command.grid)[0], rows = (*command.grid)[1];
        const std::uint64_t count = (std::uint64_t{columns} + 1) * (std::uint64_t{rows} + 1);
        if (!columns || !rows || count > 65536 ||
            !RenderPassContext::allocate_transient(layout, static_cast<std::uint32_t>(count),
                                                   columns * rows * 6, tvb, tib))
            return false;
        QuadVertex corners[4];
        write_quad_vertices(command, 1.0f, corners);
        auto* vertices = reinterpret_cast<QuadVertex*>(tvb.data);
        auto* grid_indices = reinterpret_cast<std::uint16_t*>(tib.data);
        for (std::uint32_t y = 0; y <= rows; ++y)
            for (std::uint32_t x = 0; x <= columns; ++x) {
                const float u = static_cast<float>(x) / columns, v = static_cast<float>(y) / rows;
                const auto blend = [&](float QuadVertex::*field) {
                    return std::lerp(std::lerp(corners[0].*field, corners[1].*field, u),
                                     std::lerp(corners[3].*field, corners[2].*field, u), v);
                };
                vertices[y * (columns + 1) + x] = {blend(&QuadVertex::x), blend(&QuadVertex::y),
                                                   blend(&QuadVertex::u), blend(&QuadVertex::v),
                                                   corners[0].r,          corners[0].g,
                                                   corners[0].b,          corners[0].a};
            }
        std::size_t index = 0;
        for (std::uint32_t y = 0; y < rows; ++y)
            for (std::uint32_t x = 0; x < columns; ++x) {
                const auto a = static_cast<std::uint16_t>(y * (columns + 1) + x);
                const auto b = static_cast<std::uint16_t>(a + 1);
                const auto d = static_cast<std::uint16_t>(a + columns + 1);
                const auto c = static_cast<std::uint16_t>(d + 1);
                for (auto vertex : {a, b, c, a, c, d})
                    grid_indices[index++] = vertex;
            }
        RenderPassContext::bind_transient(tvb, tib);
        return true;
    }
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
bool submit_default_quad_run(RenderHost& host, std::span<const QuadCommand> run, QuadRunKey key,
                             float opacity, std::optional<RasterScissor> scissor,
                             uint16_t sampler_uniform, uint16_t quad_program)
{
    if (!bgfx::isValid(bgfx::ProgramHandle{quad_program}) ||
        !bgfx::isValid(bgfx::TextureHandle{key.texture}) ||
        !bgfx::isValid(bgfx::UniformHandle{sampler_uniform}))
        return false;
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
bool submit_ordered_quads(RenderHost& host, const QuadBatch& batch, float opacity, GetView get_view,
                          SubmitSingle submit_single, RecordRun record_run,
                          std::optional<RasterScissor> scissor, uint16_t fallback_texture,
                          uint16_t sampler_uniform, uint16_t quad_program,
                          bool require_complete = false)
{
    const auto& commands = batch.commands();
    constexpr std::size_t max_quads = 2048;
    std::size_t i = 0;
    while (i < commands.size()) {
        const auto& command = commands[i];
        if (command.material.valid() || command.video_alpha_mask || command.video_alpha_required ||
            command.surface_source || command.grid) {
            if (!submit_single(command, get_view(command)) && require_complete)
                return false;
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
            if (next.material.valid() || next.video_alpha_mask || next.video_alpha_required ||
                next.surface_source || next.grid)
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
                if (!submit_single(commands[i], key.view) && require_complete)
                    return false;
            } else
                record_run(key.view, static_cast<std::uint32_t>(chunk - 1));
            i += chunk;
        }
    }
    return true;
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
        [this](const QuadCommand& command, bgfx::ViewId view) {
            return submit_quad(command, view, 1.0f);
        },
        [this](bgfx::ViewId view, std::uint32_t merged) {
            record_spatial_view(view);
            m_render_host->record_merge(merged);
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
            return submit_quad(command, view, opacity);
        },
        [this](bgfx::ViewId view, std::uint32_t merged) {
            record_spatial_view(view);
            m_render_host->record_merge(merged);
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
            return submit_quad(command, target_view, opacity);
        },
        [this](bgfx::ViewId target_view, std::uint32_t merged) {
            record_spatial_view(target_view);
            m_render_host->record_merge(merged);
        },
        scissor, m_white_texture, m_sampler, m_quad_program);
}

void Renderer::draw_stage_canvas(const QuadBatch& batch, Rect viewport, WorldCompositionPass pass,
                                 float opacity)
{
    if (!m_initialized || !bgfx::isValid(bgfx::ProgramHandle{m_quad_program}))
        return;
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
    const auto scissor = RasterizationPolicy::clip_scissor(
        RasterizationPolicy::contain_transformed_scissor(
            {viewport.x * sx, viewport.y * sy, viewport.width * sx, viewport.height * sy}),
        raster.width, raster.height);
    if (scissor.empty())
        return;
    opacity = std::clamp(opacity, 0.0f, 1.0f);
    // Deliberately use one sequential view for all planes and viewport outputs.
    // Separate background/content views would reorder overlapping Stage outputs.
    submit_ordered_quads(
        *m_render_host, batch, opacity, [view](const QuadCommand&) { return view; },
        [this, opacity, scissor](const QuadCommand& command, bgfx::ViewId target_view) {
            return submit_quad(command, target_view, opacity, scissor);
        },
        [this](bgfx::ViewId target_view, std::uint32_t merged) {
            record_spatial_view(target_view);
            m_render_host->record_merge(merged);
        },
        scissor, m_white_texture, m_sampler, m_quad_program);
}

core::Result<std::vector<RetainedDirectCanvasBatchLease>, core::Diagnostics>
Renderer::retain_direct_canvas(std::span<const QuadBatch* const> batches)
{
    using Result = core::Result<std::vector<RetainedDirectCanvasBatchLease>, core::Diagnostics>;
    const auto reject = [](const char* code, const char* message) {
        return Result::failure({{.code = code, .message = message}});
    };
    if (!m_initialized)
        return reject("stage.canvas_renderer_unavailable", "Direct Canvas renderer unavailable");
    std::size_t total = 0;
    std::vector<RetainedDirectCanvasBatchLease> packets;
    packets.reserve(batches.size());
    for (const auto* batch : batches) {
        const auto& commands = batch->commands();
        if (commands.size() > UINT32_MAX || commands.size() > SIZE_MAX - total)
            return reject("stage.transient_capacity", "Direct Canvas geometry budget exhausted");
        total += commands.size();
        auto packet = std::make_shared<RetainedDirectCanvasBatch>();
        packet->commands = *batch;
        for (std::uint32_t i = 0; i < commands.size(); ++i) {
            const auto& command = commands[i];
            if (command.surface_source || command.grid)
                return reject("stage.direct_canvas_geometry_invalid",
                              "Direct Canvas requires ordinary quads");
            if (command.video_alpha_required && !command.video_alpha_mask)
                return reject("stage.canvas_material_unavailable",
                              "Direct Canvas video alpha binding unavailable");
            RetainedDirectCanvasBatch::Draw draw;
            draw.first = i;
            if (command.video_alpha_mask) {
                draw.mask = bgfx::TextureHandle{command.video_alpha_mask->handle};
                if (!bgfx::isValid(draw.mask))
                    return reject("stage.canvas_material_unavailable",
                                  "Direct Canvas video alpha binding unavailable");
            }
            if (command.material.valid()) {
                draw.material.emplace();
                std::uint16_t program = UINT16_MAX;
                if (!bind_material_quad(command, ViewWorldTargetContent, program, &*draw.material))
                    return reject("stage.canvas_material_unavailable",
                                  "Direct Canvas Material binding unavailable");
                draw.program = bgfx::ProgramHandle{program};
            } else {
                const bool masked = bgfx::isValid(draw.mask);
                draw.program = bgfx::ProgramHandle{masked ? m_video_alpha_program : m_quad_program};
                draw.texture = bgfx::TextureHandle{command.texture.valid() ? command.texture.handle
                                                                           : m_white_texture};
                draw.sampler = command.texture.valid() ? command.texture_sampler
                                                       : MaterialTextureSampler::ClampLinear;
                if (!bgfx::isValid(draw.program) || !bgfx::isValid(draw.texture) ||
                    !bgfx::isValid(bgfx::UniformHandle{m_sampler}) ||
                    (masked && !bgfx::isValid(bgfx::UniformHandle{m_video_alpha_sampler})))
                    return reject("stage.canvas_material_unavailable",
                                  "Direct Canvas built-in binding unavailable");
                if (!masked && !packet->draws.empty()) {
                    auto& last = packet->draws.back();
                    if (!last.material && !bgfx::isValid(last.mask) &&
                        last.program.idx == draw.program.idx &&
                        last.texture.idx == draw.texture.idx && last.sampler == draw.sampler &&
                        last.count < 2048) {
                        ++last.count;
                        continue;
                    }
                }
            }
            packet->draws.push_back(std::move(draw));
        }
        packets.push_back(std::move(packet));
    }
    return Result::success(std::move(packets));
}

core::Result<std::vector<DirectCanvasBatchLease>, core::Diagnostics>
Renderer::prepare_direct_canvas(std::span<const RetainedDirectCanvasBatchLease> batches)
{
    using Result = core::Result<std::vector<DirectCanvasBatchLease>, core::Diagnostics>;
    const auto reject = [](const char* code, const char* message) {
        return Result::failure({{.code = code, .message = message}});
    };
    std::size_t total = 0;
    for (const auto& batch : batches) {
        if (!batch || batch->commands.commands().size() > SIZE_MAX - total)
            return reject("stage.transient_capacity", "Invalid retained Canvas batch");
        total += batch->commands.commands().size();
    }
    if (total > m_render_host->direct_canvas.remaining())
        return reject("stage.transient_capacity", "Direct Canvas reserved geometry exhausted");
    std::vector<DirectCanvasBatchLease> result;
    result.reserve(batches.size());
    for (const auto& retained : batches) {
        auto packet = std::make_shared<PreparedDirectCanvasBatch>();
        packet->retained = retained;
        packet->frame = m_render_host->last_submitted_bgfx_frame();
        const auto& commands = retained->commands.commands();
        for (const auto& draw : retained->draws) {
            auto first = draw.first;
            auto remaining = draw.count;
            while (remaining) {
                const auto slice = m_render_host->direct_canvas.take(remaining);
                if (!slice)
                    return reject("stage.transient_capacity",
                                  "Direct Canvas reserved geometry exhausted");
                auto* vertices =
                    reinterpret_cast<QuadVertex*>(slice->vertices.data) + slice->first_quad * 4;
                auto* indices =
                    reinterpret_cast<std::uint16_t*>(slice->indices.data) + slice->first_quad * 6;
                constexpr std::uint16_t pattern[]{0, 1, 2, 0, 2, 3};
                for (std::uint32_t j = 0; j < slice->quads; ++j) {
                    write_quad_vertices(commands[first + j], 1, vertices + j * 4);
                    for (std::uint32_t k = 0; k < 6; ++k)
                        indices[j * 6 + k] = static_cast<std::uint16_t>(j * 4 + pattern[k]);
                }
                packet->draws.push_back({&draw, *slice});
                first += slice->quads;
                remaining -= slice->quads;
            }
        }
        result.push_back(std::move(packet));
    }
    return Result::success(std::move(result));
}

core::Result<void, core::Diagnostics>
Renderer::admit_direct_canvas(std::span<const QuadBatch* const> batches, std::size_t quad_budget,
                              const QuadBatch* binding_samples)
{
    using Result = core::Result<void, core::Diagnostics>;
    auto prepared = retain_direct_canvas(batches);
    if (!prepared)
        return Result::failure(std::move(prepared).error());
    if (binding_samples && !binding_samples->empty()) {
        const QuadBatch* samples[] = {binding_samples};
        auto bindings = retain_direct_canvas(samples);
        if (!bindings)
            return Result::failure(std::move(bindings).error());
    }
    std::size_t count = 0;
    for (const auto* batch : batches)
        count += batch->commands().size();
    if (!m_render_host->direct_canvas.reserve(std::max(quad_budget, count), quad_vertex_layout()))
        return Result::failure({{.code = "stage.transient_capacity",
                                 .message = "Direct Canvas geometry reservation unavailable"}});
    return Result::success();
}

core::Result<std::vector<DirectCanvasBatchLease>, core::Diagnostics>
Renderer::prepare_direct_canvas(std::span<const QuadBatch* const> batches)
{
    auto retained = retain_direct_canvas(batches);
    if (!retained)
        return core::Result<std::vector<DirectCanvasBatchLease>, core::Diagnostics>::failure(
            std::move(retained).error());
    return prepare_direct_canvas(retained.value());
}

void Renderer::renew_direct_canvas_reservation()
{
    if (m_direct_canvas_next_budget &&
        !m_render_host->direct_canvas.reserve(m_direct_canvas_next_budget, quad_vertex_layout()))
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Committed direct Canvas reservation lost");
}

void Renderer::submit_direct_canvas(const PreparedDirectCanvasBatch& batch, std::uint16_t view,
                                    std::optional<RasterScissor> clip)
{
    if (batch.frame != m_render_host->last_submitted_bgfx_frame()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Expired direct Canvas submission");
        return;
    }
    for (const auto& submission : batch.draws) {
        const auto& draw = *submission.binding;
        const auto& slice = submission.geometry;
        bgfx::setVertexBuffer(0, &slice.vertices, slice.first_quad * 4, slice.quads * 4);
        bgfx::setIndexBuffer(&slice.indices, slice.first_quad * 6, slice.quads * 6);
        if (draw.material)
            draw.material->bind();
        else {
            bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, draw.texture,
                             bgfx_sampler_flags(draw.sampler));
            if (bgfx::isValid(draw.mask))
                bgfx::setTexture(1, bgfx::UniformHandle{m_video_alpha_sampler}, draw.mask,
                                 bgfx_sampler_flags(MaterialTextureSampler::ClampNearest));
        }
        bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                       BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));
        if (clip)
            bgfx::setScissor(
                static_cast<std::uint16_t>(clip->x), static_cast<std::uint16_t>(clip->y),
                static_cast<std::uint16_t>(clip->width), static_cast<std::uint16_t>(clip->height));
        else
            bgfx::setScissor(UINT16_MAX);
        record_spatial_view(view);
        m_render_host->record_merge(slice.quads - 1);
        m_render_host->pass(view).submit(draw.program);
    }
}

void Renderer::draw_direct_canvas(const PreparedDirectCanvasBatch& batch, Rect viewport,
                                  WorldCompositionPass pass)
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
    const auto clip = RasterizationPolicy::clip_scissor(
        RasterizationPolicy::contain_transformed_scissor(
            {viewport.x * sx, viewport.y * sy, viewport.width * sx, viewport.height * sy}),
        raster.width, raster.height);
    if (!clip.empty())
        submit_direct_canvas(batch, view, clip);
}

void Renderer::draw_direct_world_overlay(const PreparedDirectCanvasBatch& batch, std::uint16_t view)
{
    float ortho[16]{};
    ortho[0] = 2.0f / static_cast<float>(reference_width());
    ortho[5] = -2.0f / static_cast<float>(reference_height());
    ortho[10] = 1.0f;
    ortho[12] = -1.0f;
    ortho[13] = 1.0f;
    ortho[15] = 1.0f;
    bgfx::setViewTransform(view, nullptr, ortho);
    submit_direct_canvas(batch, view,
                         current_scissor().active ? std::optional{current_ui_raster_scissor()}
                                                  : std::nullopt);
}

core::Result<RenderSurfaceLease, core::Diagnostics>
Renderer::allocate_stage_surface(Rect viewport, bool with_depth)
{
    using Result = core::Result<RenderSurfaceLease, core::Diagnostics>;
    if (!m_initialized || reference_width() <= 0 || reference_height() <= 0)
        return Result::failure({{.code = "stage.surface_renderer_unavailable",
                                 .message = "Stage RenderHost is not initialized"}});
    const auto width = std::ceil(viewport.width * world_raster().size.width / reference_width());
    const auto height =
        std::ceil(viewport.height * world_raster().size.height / reference_height());
    if (!std::isfinite(width) || !std::isfinite(height) || width <= 0 || height <= 0 ||
        width > UINT16_MAX || height > UINT16_MAX)
        return Result::failure({{.code = "stage.surface_extent_invalid",
                                 .message = "Invalid Stage surface raster extent"}});
    const RenderSurfaceExtent extent{static_cast<std::uint16_t>(width),
                                     static_cast<std::uint16_t>(height)};
    auto allocated = with_depth ? m_render_host->create_color_depth_surface(extent)
                                : m_render_host->create_color_surface(extent);
    if (!allocated)
        return Result::failure({allocated.error()});
    if (!m_surface_lifetime)
        m_surface_lifetime = std::make_shared<int>(0);
    const std::weak_ptr<int> lifetime = m_surface_lifetime;
    return Result::success(
        RenderSurfaceLease(new RetainedRenderSurface{allocated.value(), extent},
                           [this, lifetime](const RetainedRenderSurface* resource) {
                               if (!lifetime.expired())
                                   (void)m_render_host->release_surface(resource->surface);
                               delete resource;
                           }));
}

namespace {

struct MeshVertex {
    float x, y, z, u, v, r, g, b, a;
};

bgfx::VertexLayout mesh_vertex_layout()
{
    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Float)
        .end();
    return layout;
}

bool submit_world_mesh(RenderHost& host, bgfx::ViewId view, const WorldMeshCommand& command,
                       std::uint16_t mesh_program, std::uint16_t surface_program,
                       std::uint16_t white_texture, std::uint16_t sampler)
{
    auto texture =
        bgfx::TextureHandle{command.texture.valid() ? command.texture.handle : white_texture};
    auto uv = command.uv;
    auto program = bgfx::ProgramHandle{mesh_program};
    if (command.surface_source) {
        const auto sampled = host.sampler_texture(*command.surface_source, view);
        if (!sampled)
            return false;
        texture = sampled.value();
        uv = RenderHost::surface_uv(uv);
        program = bgfx::ProgramHandle{surface_program};
    }
    if (!bgfx::isValid(texture) || !bgfx::isValid(program))
        return false;

    const bool box = std::holds_alternative<core::InputBox>(command.shape);
    bgfx::TransientVertexBuffer tvb;
    bgfx::TransientIndexBuffer tib;
    if (!RenderPassContext::allocate_transient(mesh_vertex_layout(), box ? 24 : 4, box ? 36 : 6,
                                               tvb, tib))
        return false;
    auto* vertices = reinterpret_cast<MeshVertex*>(tvb.data);
    auto* indices = reinterpret_cast<std::uint16_t*>(tib.data);
    std::uint16_t face = 0;
    const auto write_face = [&](std::array<Vec3, 4> corners) {
        const auto base = static_cast<std::uint16_t>(face * 4);
        const std::array<Vec2, 4> uvs{{{uv.x, uv.y},
                                       {uv.x + uv.width, uv.y},
                                       {uv.x + uv.width, uv.y + uv.height},
                                       {uv.x, uv.y + uv.height}}};
        for (std::size_t i = 0; i < corners.size(); ++i) {
            const auto p = corners[i];
            const auto t = uvs[i];
            const auto c = command.color;
            vertices[base + i] = {p.x, p.y, p.z, t.x, t.y, c.r, c.g, c.b, c.a};
        }
        for (const auto index : {0, 1, 2, 0, 2, 3})
            *indices++ = static_cast<std::uint16_t>(base + index);
        ++face;
    };
    if (const auto* rect = std::get_if<Rect>(&command.shape)) {
        const auto x = rect->x, y = rect->y, r = x + rect->width, t = y + rect->height;
        write_face({{{x, t, 0}, {r, t, 0}, {r, y, 0}, {x, y, 0}}});
    } else {
        const auto& bounds = std::get<core::InputBox>(command.shape);
        const auto a = bounds.minimum, b = bounds.maximum;
        write_face({{{a.x, b.y, b.z}, {b.x, b.y, b.z}, {b.x, a.y, b.z}, {a.x, a.y, b.z}}});
        write_face({{{b.x, b.y, a.z}, {a.x, b.y, a.z}, {a.x, a.y, a.z}, {b.x, a.y, a.z}}});
        write_face({{{a.x, b.y, a.z}, {a.x, b.y, b.z}, {a.x, a.y, b.z}, {a.x, a.y, a.z}}});
        write_face({{{b.x, b.y, b.z}, {b.x, b.y, a.z}, {b.x, a.y, a.z}, {b.x, a.y, b.z}}});
        write_face({{{a.x, b.y, a.z}, {b.x, b.y, a.z}, {b.x, b.y, b.z}, {a.x, b.y, b.z}}});
        write_face({{{a.x, a.y, b.z}, {b.x, a.y, b.z}, {b.x, a.y, a.z}, {a.x, a.y, a.z}}});
    }
    bgfx::setTransform(command.world.data());
    bgfx::setTexture(0, bgfx::UniformHandle{sampler}, texture,
                     bgfx_sampler_flags(command.texture_sampler));
    auto state = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_DEPTH_TEST_LEQUAL;
    if (command.transparent)
        state |= BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
    else
        state |= BGFX_STATE_WRITE_Z;
    bgfx::setState(state);
    bgfx::setScissor(UINT16_MAX);
    host.pass(view).submit_transient(program, tvb, tib);
    return true;
}

core::Result<std::vector<RenderPassDeclaration>, core::Diagnostics>
stage_surface_declarations(const RenderHost& host, std::span<const StageSurfacePass> passes,
                           std::uint16_t offset)
{
    using Result = core::Result<std::vector<RenderPassDeclaration>, core::Diagnostics>;
    const auto geometry_count = std::ranges::count_if(passes, [](const auto& pass) {
        return !std::holds_alternative<LayoutSurfaceBatch>(pass.content);
    });
    const auto panel_count = passes.size() - static_cast<std::size_t>(geometry_count);
    if (panel_count > layout_surface_producer_capacity)
        return Result::failure({{.code = "stage.layout_surface_pass_capacity",
                                 .message = "LayoutSurface producer reservations are exhausted"}});
    if (geometry_count > stage_producer_capacity - offset)
        return Result::failure({{.code = "stage.surface_pass_capacity",
                                 .message = "Stage surface producer view budget exhausted"}});
    std::vector<RenderPassDeclaration> declarations;
    declarations.reserve(passes.size());
    std::uint16_t next = stage_producer_begin + 2 * offset;
    for (const auto& pass : passes) {
        if (!pass.target || !host.live(pass.target->surface) || !std::isfinite(pass.viewport.x) ||
            !std::isfinite(pass.viewport.y) || !std::isfinite(pass.viewport.width) ||
            !std::isfinite(pass.viewport.height) || pass.viewport.width <= 0 ||
            pass.viewport.height <= 0)
            return Result::failure({{.code = "stage.surface_stale",
                                     .message = "Stage surface generation is unavailable"}});
        const bool layout = std::holds_alternative<LayoutSurfaceBatch>(pass.content);
        const auto view = layout ? layout_surface_view_begin : next;
        if (!layout)
            next += 2;
        const auto* caps = bgfx::getCaps();
        if (!caps || (layout ? layout_surface_view_end : view) >= caps->limits.maxViews)
            return Result::failure(
                {{.code = "stage.surface_view_unavailable",
                  .message = "Stage producer view is not available on this device"}});
        RenderPassDeclaration declaration{pass.target->surface,
                                          {},
                                          view,
                                          layout ? layout_surface_view_end
                                                 : static_cast<std::uint16_t>(view + 1)};
        const auto collect = [&](const auto& commands) {
            for (const auto& command : commands)
                if (command.surface_source &&
                    std::ranges::find(declaration.inputs, *command.surface_source) ==
                        declaration.inputs.end())
                    declaration.inputs.push_back(*command.surface_source);
        };
        if (const auto* batch = std::get_if<QuadBatch>(&pass.content))
            collect(batch->commands());
        else if (const auto* material = std::get_if<LayoutSurfaceMaterialBatch>(&pass.content))
            collect(material->batch.commands());
        else if (!layout) {
            if (!host.has_depth(pass.target->surface))
                return Result::failure({{.code = "stage.world_depth_required",
                                         .message = "World Stage pass requires a depth target"}});
            collect(std::get<WorldMeshBatch>(pass.content).commands);
        }
        declarations.push_back(std::move(declaration));
    }
    return Result::success(std::move(declarations));
}

} // namespace

core::Result<void, core::Diagnostics>
Renderer::validate_stage_surface_passes(std::span<const StageSurfacePass> passes) const
{
    using Result = core::Result<void, core::Diagnostics>;
    if (passes.empty())
        return Result::success();
    for (const auto& pass : passes) {
        const auto* material = std::get_if<LayoutSurfaceMaterialBatch>(&pass.content);
        if (!material)
            continue;
        const auto& commands = material->batch.commands();
        if (commands.size() != 1 || !commands.front().surface_source || !m_shader_materials)
            return Result::failure(
                {{.code = "stage.layout_surface_material_invalid",
                  .message = "LayoutSurface Material must bind one panel surface"}});
        const auto* definition = find_material(*m_shader_materials, commands.front().material);
        if (!definition || definition->role != ShaderRole::Engine2D)
            return Result::failure(
                {{.code = "stage.layout_surface_material_invalid",
                  .message = "LayoutSurface Material must use engine-2d shader role"}});
        const auto resolved =
            resolve_material_shader_program(*m_shader_materials, commands.front().material,
                                            m_render_host->shader_program_cache->active_variant());
        if (!resolved.program ||
            std::ranges::none_of(resolved.program->samplers,
                                 [](const auto& sampler) { return sampler.name == "s_texColor"; }))
            return Result::failure(
                {{.code = "stage.layout_surface_material_invalid",
                  .message = "LayoutSurface Material requires a resolved s_texColor sampler"}});
    }
    if (std::ranges::any_of(passes,
                            [](const auto& pass) {
                                return std::holds_alternative<WorldMeshBatch>(pass.content);
                            }) &&
        (!bgfx::isValid(bgfx::ProgramHandle{m_world_mesh_program}) ||
         !bgfx::isValid(bgfx::ProgramHandle{m_world_surface_program})))
        return Result::failure({{.code = "stage.world_shader_unavailable",
                                 .message = "Built-in World Stage shaders are unavailable"}});
    auto declarations = stage_surface_declarations(*m_render_host, passes, 0);
    if (!declarations)
        return Result::failure(std::move(declarations).error());
    auto valid = m_render_host->validate_passes(declarations.value());
    return valid ? Result::success() : Result::failure({std::move(valid).error()});
}

bool Renderer::layout_surface_slot_queued(std::uint16_t slot) const noexcept
{
    return std::ranges::find(m_layout_surface_submissions, slot, &LayoutSurfaceSubmission::slot) !=
           m_layout_surface_submissions.end();
}

core::Result<void, core::Diagnostics> Renderer::render_layout_surface_transaction(
    const StageSurfacePass& pass, std::uint16_t slot, bool preflight,
    const std::function<core::Result<void, core::Diagnostics>(RenderSurfaceExtent, std::uint16_t)>&
        render)
{
    using Result = core::Result<void, core::Diagnostics>;
    if (!pass.target || !m_render_host->live(pass.target->surface) ||
        slot >= layout_surface_producer_capacity || !render)
        return Result::failure({{.code = "stage.layout_producer_unavailable",
                                 .message = "LayoutSurface producer or target unavailable"}});
    const auto target = pass.target->surface;
    const bool initialized = std::ranges::find(m_initialized_layout_surfaces, target) !=
                             m_initialized_layout_surfaces.end();
    // Unchanged publications and retained transition sources already have a complete image.
    if (preflight && initialized)
        return Result::success();
    const auto recover = [&](core::Diagnostics errors) {
        if (!preflight && initialized) {
            for (const auto& error : errors)
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "[layout-surface] %s: %s",
                            error.code.c_str(), error.message.c_str());
            return Result::success();
        }
        return Result::failure(std::move(errors));
    };
    const auto queued =
        std::ranges::find(m_layout_surface_submissions, slot, &LayoutSurfaceSubmission::slot);
    if (queued != m_layout_surface_submissions.end()) {
        if (queued->target->surface == target && queued->errors.empty())
            return Result::success();
        return recover({{.code = "stage.layout_surface_pass_capacity",
                         .message = "LayoutSurface slot already submitted in this GPU frame"}});
    }

    const auto extent = pass.target->extent;
    auto allocated = m_render_host->layout_surface_scratch(slot, extent);
    if (!allocated)
        return recover({allocated.error()});
    const auto scratch = allocated.value();
    // The host owns scratch for this slot. Retain the exact published/candidate
    // generation through bgfx::frame(), even if admission subsequently rolls back.
    const auto index = m_layout_surface_submissions.size();
    m_layout_surface_submissions.push_back({slot,
                                            pass.target,
                                            {{.code = "stage.layout_producer_failed",
                                              .message = "LayoutSurface submission pending"}}});
    auto rendered = render(extent, scratch.framebuffer);
    if (!rendered) {
        m_layout_surface_submissions[index].errors = std::move(rendered).error();
        return recover(m_layout_surface_submissions[index].errors);
    }

    const auto view = layout_surface_last_view(slot);
    const auto texture = bgfx::TextureHandle{scratch.texture};
    const auto framebuffer = bgfx::FrameBufferHandle{m_render_host->framebuffer_index(target)};
    const auto program = bgfx::ProgramHandle{m_premultiplied_quad_program};
    QuadCommand copy;
    copy.rect = {0, 0, 1, 1};
    copy.uv = RenderHost::surface_uv();
    copy.texture = Texture{texture.idx};
    copy.color = {1, 1, 1, 1};
    if (!bgfx::isValid(texture) || !bgfx::isValid(framebuffer) || !bgfx::isValid(program) ||
        !m_render_host->bind_surface_quad(copy)) {
        m_layout_surface_submissions[index].errors = {
            {.code = "stage.layout_surface_promotion_failed",
             .message = "LayoutSurface copy submission unavailable"}};
        return recover(m_layout_surface_submissions[index].errors);
    }
    // The panel's dedicated final view follows every private RmlUi pass. A replace
    // copy preserves premultiplied alpha and never clears the committed target early.
    const float ortho[16]{2, 0, 0, 0, 0, -2, 0, 0, 0, 0, 1, 0, -1, 1, 0, 1};
    bgfx::setViewFrameBuffer(view, framebuffer);
    bgfx::setViewRect(view, 0, 0, extent.width, extent.height);
    bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
    bgfx::setViewClear(view, BGFX_CLEAR_NONE);
    bgfx::setViewTransform(view, nullptr, ortho);
    bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, texture);
    bgfx::setScissor(UINT16_MAX);
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
    m_render_host->pass(view).submit(program);
    m_layout_surface_submissions[index].errors.clear();
    if (!initialized)
        m_initialized_layout_surfaces.push_back(target);
    return Result::success();
}

core::Result<void, core::Diagnostics> Renderer::draw_stage_surface_passes(
    std::span<const StageSurfacePass> passes,
    const std::function<core::Result<void, core::Diagnostics>(
        const LayoutSurfaceBatch&, RenderSurfaceExtent, std::uint16_t)>& render_layout,
    bool preflight)
{
    using Result = core::Result<void, core::Diagnostics>;
    m_retained_stage_sample = false;
    if (passes.empty())
        return Result::success();
    if (!render_layout && std::ranges::any_of(passes, [](const auto& pass) {
            return std::holds_alternative<LayoutSurfaceBatch>(pass.content);
        }))
        return Result::failure({{.code = "stage.layout_producer_unavailable",
                                 .message = "LayoutSurface requires a document renderer"}});
    if (std::ranges::any_of(passes,
                            [](const auto& pass) {
                                return std::holds_alternative<WorldMeshBatch>(pass.content);
                            }) &&
        (!bgfx::isValid(bgfx::ProgramHandle{m_world_mesh_program}) ||
         !bgfx::isValid(bgfx::ProgramHandle{m_world_surface_program})))
        return Result::failure({{.code = "stage.world_shader_unavailable",
                                 .message = "Built-in World Stage shaders are unavailable"}});
    auto planned = stage_surface_declarations(*m_render_host, passes, 0);
    if (!planned)
        return Result::failure(std::move(planned).error());
    auto& declarations = planned.value();
    const auto initialized = [&](RenderSurface surface) {
        return std::ranges::find(m_initialized_stage_surfaces, surface) !=
               m_initialized_stage_surfaces.end();
    };
    const auto recover = [&](core::Diagnostics errors) {
        bgfx::discard();
        if (!preflight && std::ranges::all_of(passes, [&](const auto& pass) {
                return std::holds_alternative<LayoutSurfaceBatch>(pass.content) ||
                       initialized(pass.target->surface);
            })) {
            m_retained_stage_sample = true;
            for (const auto& error : errors)
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "[stage] %s: %s", error.code.c_str(),
                            error.message.c_str());
            return Result::success();
        }
        return Result::failure(std::move(errors));
    };
    // Reject oversized candidates before consuming the transient arena. In
    // particular, keep enough headroom for the already published presentation's
    // fullscreen/output composites if this candidate is rejected. Use the
    // larger vertex stride and a conservative per-command alignment allowance.
    std::uint64_t vertices = 64 + 5 * RenderSurfacePool::capacity,
                  indices = 96 + 6 * RenderSurfacePool::capacity;
    std::uint16_t needed_slots = 0;
    for (const auto& pass : passes) {
        if (std::holds_alternative<LayoutSurfaceBatch>(pass.content))
            continue;
        if (std::ranges::any_of(m_stage_surface_submissions,
                                [&](const auto& submitted) {
                                    return submitted.target->surface == pass.target->surface;
                                }) ||
            (preflight && initialized(pass.target->surface)))
            continue;
        ++needed_slots;
        vertices += 5;
        indices += 6;
        if (const auto* mesh = std::get_if<WorldMeshBatch>(&pass.content)) {
            for (const auto& command : mesh->commands) {
                const bool box = std::holds_alternative<core::InputBox>(command.shape);
                vertices += box ? 25 : 5;
                indices += box ? 36 : 6;
            }
        } else {
            const auto* material = std::get_if<LayoutSurfaceMaterialBatch>(&pass.content);
            const auto& batch = material ? material->batch : std::get<QuadBatch>(pass.content);
            for (const auto& command : batch.commands()) {
                if (command.grid) {
                    const auto [columns, rows] = *command.grid;
                    vertices += (std::uint64_t(columns) + 1) * (std::uint64_t(rows) + 1) + 1;
                    indices += std::uint64_t(columns) * rows * 6;
                } else {
                    vertices += 5;
                    indices += 6;
                }
            }
        }
    }
    const bool view_exhausted = needed_slots > stage_producer_capacity - m_stage_producer_count;
    const bool budget_exhausted =
        vertices > UINT32_MAX || indices > UINT32_MAX ||
        bgfx::getAvailTransientVertexBuffer(static_cast<std::uint32_t>(vertices),
                                            mesh_vertex_layout()) < vertices ||
        bgfx::getAvailTransientIndexBuffer(static_cast<std::uint32_t>(indices)) < indices;
    if (budget_exhausted || view_exhausted) {
        const core::Diagnostic error{
            .code = view_exhausted ? "stage.surface_pass_capacity" : "stage.transient_capacity",
            .message = view_exhausted ? "Stage producer views are queued"
                                      : "Stage transient geometry budget exhausted"};
        if (preflight)
            return Result::failure({error});
        // Publish retained surface roots for ordinary consumers. Nothing has
        // been cleared, so the previous sample is still complete.
        std::vector<RenderPassDeclaration> retained;
        for (auto declaration : declarations) {
            if (!m_render_host->pass_declared(declaration)) {
                declaration.inputs.clear();
                declaration.first_view = declaration.final_view = layout_surface_view_end;
                retained.push_back(std::move(declaration));
            }
        }
        const auto declared = m_render_host->declare_passes(retained);
        if (!declared)
            return Result::failure({declared.error()});
        return recover({error});
    }
    struct Promotion {
        std::size_t submission;
        std::uint16_t view;
        std::uint16_t texture;
        std::uint16_t framebuffer;
        RenderSurfaceExtent extent;
        bgfx::TransientVertexBuffer vertices;
        bgfx::TransientIndexBuffer indices;
    };
    std::vector<Promotion> promotions;
    std::vector<std::optional<std::size_t>> submissions(passes.size());
    std::vector<RenderPassDeclaration> new_declarations;
    for (std::size_t index = 0; index < passes.size(); ++index) {
        const auto& pass = passes[index];
        auto& declaration = declarations[index];
        if (!std::holds_alternative<LayoutSurfaceBatch>(pass.content)) {
            const auto found =
                std::ranges::find_if(m_stage_surface_submissions, [&](const auto& s) {
                    return s.target->surface == pass.target->surface;
                });
            if (found != m_stage_surface_submissions.end()) {
                declaration.first_view = found->view;
                declaration.final_view = found->view + 1;
                if (!found->success && !initialized(pass.target->surface))
                    return Result::failure(
                        {{.code = "stage.surface_submission_failed",
                          .message = "Stage candidate already failed this frame"}});
                m_retained_stage_sample = true;
            } else if (preflight && initialized(pass.target->surface)) {
                // Retained transition endpoints are immutable during admission.
                declaration.first_view = declaration.final_view = layout_surface_view_end;
                declaration.inputs.clear();
            } else {
                declaration.first_view = stage_producer_begin + 2 * m_stage_producer_count++;
                declaration.final_view = declaration.first_view + 1;
                submissions[index] = m_stage_surface_submissions.size();
                m_stage_surface_submissions.push_back({pass.target, declaration.first_view});
            }
        }
        if (!m_render_host->pass_declared(declaration))
            new_declarations.push_back(declaration);
    }
    // Register the complete graph before submission. Scratch writes do not
    // change the leased output; only the final promotion view may write it.
    const auto admitted = m_render_host->declare_passes(new_declarations);
    if (!admitted)
        return Result::failure({admitted.error()});
    for (std::size_t index = 0; index < passes.size(); ++index) {
        const auto& pass = passes[index];
        const auto view = declarations[index].first_view;
        const auto& extent = pass.target->extent;
        if (const auto* layout = std::get_if<LayoutSurfaceBatch>(&pass.content)) {
            auto rendered = render_layout(*layout, extent,
                                          m_render_host->framebuffer_index(pass.target->surface));
            if (!rendered)
                return recover(std::move(rendered).error());
            continue;
        }
        if (!submissions[index])
            continue;
        const auto slot = static_cast<std::uint16_t>((view - stage_producer_begin) / 2);
        auto scratch = m_render_host->stage_surface_scratch(
            slot, extent, std::holds_alternative<WorldMeshBatch>(pass.content));
        if (!scratch)
            return recover({scratch.error()});
        Promotion promotion{*submissions[index],
                            static_cast<std::uint16_t>(view + 1),
                            scratch.value().texture,
                            m_render_host->framebuffer_index(pass.target->surface),
                            extent,
                            {},
                            {}};
        if (!bgfx::isValid(bgfx::ProgramHandle{m_premultiplied_quad_program}) ||
            !RenderPassContext::allocate_transient(quad_vertex_layout(), 4, 6, promotion.vertices,
                                                   promotion.indices))
            return recover({{.code = "stage.surface_promotion_failed",
                             .message = "Stage promotion buffers unavailable"}});
        QuadCommand copy;
        copy.rect = {0, 0, 1, 1};
        copy.uv = RenderHost::surface_uv();
        write_quad_vertices(copy, 1.0f, reinterpret_cast<QuadVertex*>(promotion.vertices.data));
        constexpr std::uint16_t indices[]{0, 1, 2, 0, 2, 3};
        std::memcpy(promotion.indices.data, indices, sizeof(indices));
        promotions.push_back(promotion);
        bgfx::setViewFrameBuffer(view, bgfx::FrameBufferHandle{scratch.value().framebuffer});
        bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
        bgfx::setViewRect(view, 0, 0, extent.width, extent.height);
        if (const auto* world = std::get_if<WorldMeshBatch>(&pass.content)) {
            bgfx::setViewClear(view, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x00000000, 1.0f);
            m_render_host->pass(view).set_camera(world->camera);
            touch_spatial_view(view);
            for (const auto& command : world->commands)
                if (!submit_world_mesh(*m_render_host, view, command, m_world_mesh_program,
                                       m_world_surface_program, m_white_texture, m_sampler))
                    return recover({{.code = "stage.world_submission_failed",
                                     .message = "World mesh submission failed"}});
            continue;
        }
        bgfx::setViewClear(view, BGFX_CLEAR_COLOR, 0x00000000);
        float ortho[16]{};
        ortho[0] = 2 / pass.viewport.width;
        ortho[5] = -2 / pass.viewport.height;
        ortho[10] = 1;
        ortho[12] = -1 - 2 * pass.viewport.x / pass.viewport.width;
        ortho[13] = 1 + 2 * pass.viewport.y / pass.viewport.height;
        ortho[15] = 1;
        bgfx::setViewTransform(view, nullptr, ortho);
        touch_spatial_view(view);
        const RasterScissor clip{0, 0, extent.width, extent.height};
        if (const auto* material = std::get_if<LayoutSurfaceMaterialBatch>(&pass.content)) {
            for (auto command : material->batch.commands()) {
                const auto sampled =
                    command.surface_source
                        ? m_render_host->sampler_texture(*command.surface_source, view)
                        : core::DiagnosticResult<bgfx::TextureHandle>::failure(
                              {"stage.layout_surface_material_invalid", "Missing panel surface"});
                if (!sampled)
                    return recover({sampled.error()});
                command.texture = Texture{sampled.value().idx};
                command.uv = RenderHost::surface_uv(command.uv);
                if (!submit_material_quad(command, view, clip))
                    return recover({{.code = "stage.layout_surface_material_failed",
                                     .message = "LayoutSurface Material submission failed"}});
            }
            continue;
        }
        const bool complete = submit_ordered_quads(
            *m_render_host, std::get<QuadBatch>(pass.content), 1,
            [view](const QuadCommand&) { return view; },
            [this, clip](const QuadCommand& command, bgfx::ViewId target) {
                return submit_quad(command, target, 1, clip, true);
            },
            [this](bgfx::ViewId target, std::uint32_t merged) {
                record_spatial_view(target);
                m_render_host->record_merge(merged);
            },
            clip, m_white_texture, m_sampler, m_quad_program, true);
        if (!complete)
            return recover({{.code = "stage.canvas_submission_failed",
                             .message = "Canvas surface quad submission failed"}});
    }
    // No public surface is touched until every fallible critical submission
    // has completed. Interleaved view pairs make dependency sampling ordered
    // even though the promotions are queued after all scratch draws.
    const float ortho[16]{2, 0, 0, 0, 0, -2, 0, 0, 0, 0, 1, 0, -1, 1, 0, 1};
    for (const auto& promotion : promotions) {
        const auto view = promotion.view;
        bgfx::setViewFrameBuffer(view, bgfx::FrameBufferHandle{promotion.framebuffer});
        bgfx::setViewRect(view, 0, 0, promotion.extent.width, promotion.extent.height);
        bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
        bgfx::setViewClear(view, BGFX_CLEAR_NONE);
        bgfx::setViewTransform(view, nullptr, ortho);
        bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, bgfx::TextureHandle{promotion.texture});
        bgfx::setScissor(UINT16_MAX);
        bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
        m_render_host->pass(view).submit_transient(
            bgfx::ProgramHandle{m_premultiplied_quad_program}, promotion.vertices,
            promotion.indices);
        auto& submission = m_stage_surface_submissions[promotion.submission];
        submission.success = true;
        if (!initialized(submission.target->surface))
            m_initialized_stage_surfaces.push_back(submission.target->surface);
    }
    return Result::success();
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

bool Renderer::declare_surface_producer(RenderSurface surface, std::uint16_t first_view,
                                        std::uint16_t final_view)
{
    const auto result = m_render_host->declare_producer(surface, first_view, final_view);
    if (!result)
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[renderer] %s: %s", result.error().code.c_str(),
                     result.error().message.c_str());
    return static_cast<bool>(result);
}

bool Renderer::bind_surface_target(std::uint16_t view, std::optional<RenderSurface> target)
{
    const auto result = m_render_host->pass(view).set_target(target);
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

bool Renderer::configure_ordinary_world_surface()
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
    command.uv = RenderHost::surface_uv();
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
            if (screenshot_capture_frame_active())
                output_surface = m_render_host->screenshot_scene_surface();
        }
        if (!bind_surface_target(view, output_surface))
            return;
        command.texture = Texture{sample_surface(input_surface, view, output_surface)};
        if (!command.texture.valid())
            return;
        if (local_output)
            bgfx::setViewRect(view, 0, 0, m_postprocess_scene_width, m_postprocess_scene_height);
        if (!submit_postprocess_quad(command, view, input_surface, output_surface))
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

void Renderer::finalize_screenshot_capture()
{
    m_render_host->finalize_screenshot_capture(
        m_presentation, m_bar_color_rgba,
        [this](const QuadCommand& command, bgfx::ViewId view) { submit_copy_quad(command, view); });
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
    if (admit_world_transition_surfaces(mode, true))
        return true;
    // A resize can exhaust the pool while both old and replacement targets
    // are live. Keep drawing the admitted transition at its prior extent.
    return m_world_transition_scene_count != 0 &&
           admit_world_transition_surfaces(mode, true, {}, true);
}

bool Renderer::reserve_world_transition_surfaces(WorldTransitionSceneMode mode,
                                                 const std::function<bool()>& admit)
{
    return admit_world_transition_surfaces(mode, false, admit);
}

bool Renderer::admit_world_transition_surfaces(WorldTransitionSceneMode mode, bool bind_passes,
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
    command.uv = RenderHost::surface_uv();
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
    command.uv = RenderHost::surface_uv();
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
    m_world_mesh_program = shader_loader.load_program(SystemShader::WorldMesh).idx;
    m_world_surface_program = shader_loader.load_program(SystemShader::WorldSurface).idx;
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
    if (bgfx::isValid(bgfx::ProgramHandle{m_world_mesh_program}))
        bgfx::destroy(bgfx::ProgramHandle{m_world_mesh_program});
    if (bgfx::isValid(bgfx::ProgramHandle{m_world_surface_program}))
        bgfx::destroy(bgfx::ProgramHandle{m_world_surface_program});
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
    m_world_mesh_program = UINT16_MAX;
    m_world_surface_program = UINT16_MAX;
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

bool Renderer::submit_quad(const QuadCommand& command, std::uint16_t view, float opacity,
                           std::optional<RasterScissor> raster_clip, bool require_complete)
{
    QuadCommand adjusted = command;
    adjusted.color.a *= opacity;
    if (adjusted.surface_source) {
        const auto sampled = m_render_host->sampler_texture(*adjusted.surface_source, view);
        if (!sampled)
            return false;
        adjusted.texture = Texture{sampled.value().idx};
        adjusted.uv = RenderHost::surface_uv(adjusted.uv);
        if (adjusted.material.valid())
            return submit_material_quad(adjusted, view, raster_clip);
        return submit_premultiplied_quad(adjusted, view, true, raster_clip);
    }
    if (adjusted.video_alpha_required && !adjusted.video_alpha_mask)
        return false;
    if (adjusted.material.valid()) {
        if (submit_material_quad(adjusted, view, raster_clip))
            return true;
        // Do not discard authored Material behavior by silently substituting
        // the default transparent-video shader on an invalid Material.
        if (require_complete || adjusted.video_alpha_required)
            return false;
    }
    return submit_default_quad(adjusted, view, raster_clip);
}

bool Renderer::submit_material_quad(const QuadCommand& command)
{
    return submit_material_quad(command, game_layer_view_id(command.layer));
}

bool Renderer::submit_material_quad(const QuadCommand& command, std::uint16_t view,
                                    std::optional<RasterScissor> raster_clip)
{
    std::uint16_t program = UINT16_MAX;
    if (!bind_material_quad(command, view, program, nullptr) || !set_quad_buffers(command))
        return false;

    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                   BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));

    const auto scissor = current_scissor();
    if (raster_clip || scissor.active) {
        const RasterScissor raster_scissor =
            raster_clip ? *raster_clip : current_ui_raster_scissor();
        bgfx::setScissor(static_cast<std::uint16_t>(raster_scissor.x),
                         static_cast<std::uint16_t>(raster_scissor.y),
                         static_cast<std::uint16_t>(raster_scissor.width),
                         static_cast<std::uint16_t>(raster_scissor.height));
    } else {
        bgfx::setScissor(UINT16_MAX);
    }

    record_spatial_view(view);
    m_render_host->pass(view).submit(bgfx::ProgramHandle{program});
    return true;
}

bool Renderer::bind_material_quad(const QuadCommand& command, std::uint16_t view,
                                  std::uint16_t& program, PreparedMaterialBindings* prepared)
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
        .prepared = prepared,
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
        if (command.surface_source) {
            const std::array surfaces{
                RenderSurfaceSamplerBinding{"s_texColor", *command.surface_source}};
            const auto result = m_render_host->pass(view).bind_material(
                *m_shader_materials, command.material, bind_inputs, surfaces, std::nullopt,
                &diagnostics);
            if (!result)
                return false;
            bound = result.value();
        } else {
            bound = m_render_host->material_binder->bind_material(
                *m_shader_materials, command.material, bind_inputs, &diagnostics);
        }
    }
    for (const auto& diagnostic : diagnostics) {
        SDL_Log("[renderer] material diagnostic: %s: %s", diagnostic.context.c_str(),
                diagnostic.message.c_str());
    }
    if (!bound.ok || !bgfx::isValid(bound.program) || (prepared && !diagnostics.empty()))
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
        if (system_quad && command.surface_source) {
            if (!bgfx::isValid(bgfx::ProgramHandle{m_premultiplied_quad_program}))
                return false;
            bound.program = bgfx::ProgramHandle{m_premultiplied_quad_program};
        } else if (system_quad && command.video_alpha_mask) {
            if (!bgfx::isValid(bgfx::ProgramHandle{m_video_alpha_program}))
                return false;
            bound.program = bgfx::ProgramHandle{m_video_alpha_program};
        }
        const auto stage = static_cast<std::uint8_t>(system_quad ? 1 : 15);
        constexpr auto flags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP |
                               BGFX_SAMPLER_MIN_POINT | BGFX_SAMPLER_MAG_POINT |
                               BGFX_SAMPLER_MIP_POINT;
        if (prepared)
            prepared->samplers.push_back(
                {stage, bgfx::UniformHandle{m_video_alpha_sampler}, mask, flags});
        else
            bgfx::setTexture(stage, bgfx::UniformHandle{m_video_alpha_sampler}, mask, flags);
    }

    program = bound.program.idx;
    return true;
}

bool Renderer::submit_postprocess_quad(const QuadCommand& command, std::uint16_t view,
                                       RenderSurface input, std::optional<RenderSurface> output)
{
    if (!m_shader_materials || !m_render_host->material_binder)
        return false;

    std::vector<ShaderProgramDiagnostic> diagnostics;
    auto inputs = m_shader_standard_inputs;
    inputs.paint_dimensions = {command.rect.width, command.rect.height};
    const std::array surface_bindings = {RenderSurfaceSamplerBinding{"s_texColor", input}};
    const auto binding =
        m_render_host->pass(view).bind_material(*m_shader_materials, command.material,
                                                BgfxMaterialBindInputs{
                                                    .role = ShaderRole::Postprocess,
                                                    .quad_command = &command,
                                                    .standard_inputs = inputs,
                                                },
                                                surface_bindings, output, &diagnostics);
    if (!binding) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[renderer] %s: %s",
                     binding.error().code.c_str(), binding.error().message.c_str());
        return false;
    }
    const auto bound = binding.value();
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

bool Renderer::submit_default_quad(const QuadCommand& command, std::uint16_t view,
                                   std::optional<RasterScissor> raster_clip)
{
    (void)command.depth;
    const bool masked = command.video_alpha_mask.has_value();
    if (masked && (!bgfx::isValid(bgfx::ProgramHandle{m_video_alpha_program}) ||
                   !bgfx::isValid(bgfx::UniformHandle{m_video_alpha_sampler}) ||
                   !command.video_alpha_mask->valid() ||
                   !bgfx::isValid(bgfx::TextureHandle{command.video_alpha_mask->handle})))
        return false;
    if (!bgfx::isValid(bgfx::ProgramHandle{masked ? m_video_alpha_program : m_quad_program}) ||
        !bgfx::isValid(bgfx::UniformHandle{m_sampler}))
        return false;
    if (!set_quad_buffers(command))
        return false;

    const uint16_t texture = command.texture.handle;
    const bool use_texture = texture != UINT16_MAX && bgfx::isValid(bgfx::TextureHandle{texture});
    const auto texture_handle =
        use_texture ? bgfx::TextureHandle{texture} : bgfx::TextureHandle{m_white_texture};
    if (!bgfx::isValid(texture_handle))
        return false;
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
    if (raster_clip || scissor.active) {
        const RasterScissor raster_scissor =
            raster_clip ? *raster_clip : current_ui_raster_scissor();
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
    return true;
}

bool Renderer::submit_premultiplied_quad(const QuadCommand& command, std::uint16_t view, bool blend,
                                         std::optional<RasterScissor> raster_clip)
{
    if (!m_render_host->bind_surface_quad(command) && !set_quad_buffers(command))
        return false;

    const uint16_t texture = command.texture.handle;
    const bool use_texture = texture != UINT16_MAX && bgfx::isValid(bgfx::TextureHandle{texture});
    if (!use_texture || !bgfx::isValid(bgfx::ProgramHandle{m_premultiplied_quad_program}) ||
        !bgfx::isValid(bgfx::UniformHandle{m_sampler}))
        return false;

    bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, bgfx::TextureHandle{texture},
                     bgfx_backend::bgfx_sampler_flags(command.texture_sampler));
    uint64_t state = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A;
    if (blend)
        state |= BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
    bgfx::setState(state);
    if (raster_clip)
        bgfx::setScissor(static_cast<std::uint16_t>(raster_clip->x),
                         static_cast<std::uint16_t>(raster_clip->y),
                         static_cast<std::uint16_t>(raster_clip->width),
                         static_cast<std::uint16_t>(raster_clip->height));
    else
        bgfx::setScissor(UINT16_MAX);
    record_spatial_view(view);
    m_render_host->pass(view).submit(bgfx::ProgramHandle{m_premultiplied_quad_program});
    return true;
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
