#include "noveltea/renderer.hpp"
#include "noveltea/active_text_layout.hpp"

#include "bgfx_geometry_submission.hpp"
#include "bgfx_world_mesh.hpp"
#include "render/bgfx/render_host.hpp"
#include "render/bgfx/bgfx_material_binder.hpp"
#include "render/bgfx/bgfx_shader_loader.hpp"
#include "render/bgfx/bgfx_shader_program_cache.hpp"
#include "render/bgfx/bgfx_typed_asset_loader.hpp"
#include "render/bgfx/text/bgfx_text_vertex_layout.hpp"

#include <bit>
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
        bool text = false;
        stage_node_registry::BlendMode blend_mode = stage_node_registry::default_blend_mode;
        std::optional<core::ColorMatrix> color_matrix;
        std::optional<EmissionDraw> emission;
        Rect uv{};
        std::optional<std::array<float, 20>> visual_mask;
        bgfx::TextureHandle visual_mask_texture = BGFX_INVALID_HANDLE;
        std::optional<DeformationUniform> deformation;
        bgfx::TextureHandle deformation_weights = BGFX_INVALID_HANDLE;
        std::optional<Rect> clip;
    };
    QuadBatch commands;
    std::vector<Draw> draws;
};

class PreparedDirectCanvasBatch {
public:
    struct Draw {
        const RetainedDirectCanvasBatch::Draw* binding = nullptr;
        DirectCanvasArena::Slice geometry{};
        std::optional<PreparedStageTextDraw> text = std::nullopt;
        std::optional<PreparedQuadGeometry> grid = std::nullopt;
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
    if (command.overlay_triangle) {
        const std::array<QuadVertex, 4> corners{vertices[0], vertices[1], vertices[2], vertices[3]};
        for (std::size_t i = 0; i < 3; ++i) {
            const auto uv = (*command.overlay_triangle)[i];
            const auto blend = [&](float QuadVertex::*field) {
                return std::lerp(std::lerp(corners[0].*field, corners[1].*field, uv.x),
                                 std::lerp(corners[3].*field, corners[2].*field, uv.x), uv.y);
            };
            vertices[i] = {blend(&QuadVertex::x), blend(&QuadVertex::y), blend(&QuadVertex::u),
                           blend(&QuadVertex::v), corners[0].r,          corners[0].g,
                           corners[0].b,          corners[0].a};
        }
        vertices[3] = vertices[2];
    }
}

DeformationUniform pack_deformation(const QuadCommand& command)
{
    const auto& draw = *command.deformation;
    QuadVertex corners[4];
    write_quad_vertices(command, 1, corners);
    const Rect& uv = command.uv;
    const float width = uv.width != 0 ? uv.width : 1, height = uv.height != 0 ? uv.height : 1;
    const auto& artwork = draw.artwork;
    DeformationUniform result{artwork.width / width, artwork.height / height,
                              artwork.x - uv.x * artwork.width / width,
                              artwork.y - uv.y * artwork.height / height};
    const auto edge = [&](std::size_t to) {
        const float scale = to == 1 ? artwork.width : artwork.height;
        return std::array{(corners[to].x - corners[0].x) / scale,
                          (corners[to].y - corners[0].y) / scale, 0.f};
    };
    pack_deformation_draw(draw, edge(1), edge(3), result);
    return result;
}

VisualMaskDraw canvas_mask(const QuadCommand& command)
{
    auto mask = *command.visual_mask;
    if (!command.deformation || !mask.canvas_local)
        return mask;

    // Invert the final rest quad here, after any parent has changed the drawing frame.
    QuadVertex p[4];
    write_quad_vertices(command, 1, p);
    const Vec2 x{p[1].x - p[0].x, p[1].y - p[0].y};
    const Vec2 y{p[3].x - p[0].x, p[3].y - p[0].y};
    const double det = double{x.x} * y.y - double{x.y} * y.x;
    if (!det)
        return mask;
    for (auto* row : {&mask.u, &mask.v}) {
        const auto [a, b, d] = *row;
        const double u = (double{a} * y.y - double{b} * x.y) / det;
        const double v = (double{b} * x.x - double{a} * y.x) / det;
        *row = {static_cast<float>(u), static_cast<float>(v),
                static_cast<float>(d - u * p[0].x - v * p[0].y)};
    }
    mask.from_position = true;
    return mask;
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

void write_grid_geometry(const QuadCommand& command, bgfx::TransientVertexBuffer& tvb,
                         bgfx::TransientIndexBuffer& tib)
{
    QuadVertex corners[4];
    write_quad_vertices(command, 1.0f, corners);
    auto* vertices = reinterpret_cast<QuadVertex*>(tvb.data);
    write_grid_vertices(*command.grid, [&](std::size_t index, float u, float v) {
        const auto blend = [&](float QuadVertex::*field) {
            return std::lerp(std::lerp(corners[0].*field, corners[1].*field, u),
                             std::lerp(corners[3].*field, corners[2].*field, u), v);
        };
        vertices[index] = {blend(&QuadVertex::x), blend(&QuadVertex::y), blend(&QuadVertex::u),
                           blend(&QuadVertex::v), corners[0].r,          corners[0].g,
                           corners[0].b,          corners[0].a};
    });
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    if (command.editor_wireframe) {
        write_grid_lines(*command.grid, reinterpret_cast<std::uint16_t*>(tib.data));
        return;
    }
#endif
    write_grid_indices(*command.grid, {0, 1, 2, 0, 2, 3},
                       reinterpret_cast<std::uint16_t*>(tib.data));
}

void set_scissor(std::optional<RasterScissor> scissor)
{
    if (scissor)
        bgfx::setScissor(static_cast<std::uint16_t>(scissor->x),
                         static_cast<std::uint16_t>(scissor->y),
                         static_cast<std::uint16_t>(scissor->width),
                         static_cast<std::uint16_t>(scissor->height));
    else
        bgfx::setScissor(UINT16_MAX);
}

// Edges round to pixel centers, so a clip never widens past the pixels it covers. bgfx takes the
// top-left origin on every backend. Without a map the clip cannot be placed and draws nothing.
std::optional<RasterScissor> clip_scissor(const std::optional<Rect>& clip,
                                          std::optional<RasterScissor> outer,
                                          const std::optional<QuadClipMap>& map)
{
    if (!clip)
        return outer;
    if (!map)
        return RasterScissor{};
    const auto edges = RasterizationPolicy::snap_transformed_rect_edges(
        {clip->x * map->scale.x + map->offset.x, clip->y * map->scale.y + map->offset.y,
         clip->width * map->scale.x, clip->height * map->scale.y});
    const auto limit = outer.value_or(RasterScissor{0, 0, UINT16_MAX, UINT16_MAX});
    const auto left = std::max<double>(edges.x, limit.x), top = std::max<double>(edges.y, limit.y);
    const auto right = std::min<double>(double{edges.x} + edges.width, limit.x + limit.width);
    const auto bottom = std::min<double>(double{edges.y} + edges.height, limit.y + limit.height);
    if (right <= left || bottom <= top)
        return RasterScissor{};
    return RasterScissor{static_cast<std::int32_t>(left), static_cast<std::int32_t>(top),
                         static_cast<std::int32_t>(right - left),
                         static_cast<std::int32_t>(bottom - top)};
}

struct QuadRunKey {
    bgfx::ViewId view = 0;
    uint16_t texture = UINT16_MAX;
    MaterialTextureSampler sampler = MaterialTextureSampler::ClampLinear;
    stage_node_registry::BlendMode blend_mode = stage_node_registry::default_blend_mode;
    std::optional<Rect> clip;
    bool operator==(const QuadRunKey&) const = default;
};

// A single indexed submission preserves the order of translucent quads within a compatible run.
// Different views, textures, samplers, Blend Modes, clips, or specialized shaders are strict
// ordering barriers.
bool submit_default_quad_run(RenderHost& host, std::span<const QuadCommand> run, QuadRunKey key,
                             float opacity, std::optional<RasterScissor> scissor,
                             uint16_t sampler_uniform, uint16_t quad_program,
                             uint16_t output_pipeline_uniform, MaterialOutputPipeline pipeline)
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
    if (bgfx::isValid(bgfx::UniformHandle{output_pipeline_uniform})) {
        const auto value = pack_output_pipeline(pipeline, false, key.blend_mode);
        bgfx::setUniform(bgfx::UniformHandle{output_pipeline_uniform}, value.data());
    }
    bgfx::setTexture(0, bgfx::UniformHandle{sampler_uniform}, bgfx::TextureHandle{key.texture},
                     bgfx_backend::bgfx_sampler_flags(key.sampler));
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                   stage_blend_state(key.blend_mode, pipeline));
    set_scissor(scissor);
    host.pass(key.view).submit(bgfx::ProgramHandle{quad_program});
    return true;
}

// 2048 quads stay well below the 16-bit indexed-vertex limit. Transient allocation failures
// are recovered by progressively smaller chunks, falling back to the original one-quad path.
template<class GetView, class SubmitSingle, class RecordRun>
bool submit_ordered_quads(RenderHost& host, const QuadBatch& batch, float opacity, GetView get_view,
                          SubmitSingle submit_single, RecordRun record_run,
                          std::optional<RasterScissor> scissor,
                          const std::optional<QuadClipMap>& clip_map, uint16_t fallback_texture,
                          uint16_t sampler_uniform, uint16_t quad_program,
                          uint16_t output_pipeline_uniform, MaterialOutputPipeline pipeline,
                          bool require_complete = false)
{
    const auto& commands = batch.commands();
    constexpr std::size_t max_quads = 2048;
    std::size_t i = 0;
    while (i < commands.size()) {
        const auto& command = commands[i];
        if (command.text || command.particles || command.material.valid() ||
            command.video_alpha_mask || command.video_alpha_required || command.surface_source ||
            command.grid || command.premultiplied_texture || command.color_matrix ||
            command.emission || command.visual_mask) {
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
                                                 : MaterialTextureSampler::ClampLinear,
                             .blend_mode = command.blend_mode,
                             .clip = command.clip};
        const auto run_scissor = clip_scissor(command.clip, scissor, clip_map);
        std::size_t end = i + 1;
        while (end < commands.size() && end - i < max_quads) {
            const auto& next = commands[end];
            if (next.text || next.particles || next.material.valid() || next.video_alpha_mask ||
                next.video_alpha_required || next.surface_source || next.grid ||
                next.color_matrix || next.emission || next.visual_mask)
                break;
            const auto next_handle = bgfx::TextureHandle{next.texture.handle};
            const bool next_textured = next.texture.valid() && bgfx::isValid(next_handle);
            const QuadRunKey next_key{.view = get_view(next),
                                      .texture = next_textured ? next_handle.idx : fallback_texture,
                                      .sampler = next_textured
                                                     ? next.texture_sampler
                                                     : MaterialTextureSampler::ClampLinear,
                                      .blend_mode = next.blend_mode,
                                      .clip = next.clip};
            if (!(key == next_key))
                break;
            ++end;
        }
        if (command.clip && run_scissor->empty()) {
            i = end;
            continue;
        }
        while (i < end) {
            std::size_t chunk = end - i;
            while (chunk > 1 &&
                   !submit_default_quad_run(host, std::span(commands).subspan(i, chunk), key,
                                            opacity, run_scissor, sampler_uniform, quad_program,
                                            output_pipeline_uniform, pipeline))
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

} // namespace

namespace bgfx_backend {

bgfx::ViewId QuadLayerViews::for_layer(GameLayer layer) const noexcept
{
    switch (layer) {
    case GameLayer::Background:
        return background;
    case GameLayer::Foreground:
        return foreground;
    case GameLayer::UIOverlay:
        return ui_overlay;
    default:
        return main;
    }
}

bool GeometrySubmission::ready() const noexcept
{
    return bgfx::isValid(bgfx::ProgramHandle{m_quad_program});
}

bool GeometrySubmission::world_mesh_ready() const noexcept
{
    return bgfx::isValid(bgfx::ProgramHandle{m_world_mesh_program}) &&
           bgfx::isValid(bgfx::ProgramHandle{m_world_surface_program}) &&
           bgfx::isValid(bgfx::ProgramHandle{m_engine_3d_unlit_program});
}

template<class GetView>
bool GeometrySubmission::submit_ordered(const QuadBatch& batch, float opacity, GetView get_view,
                                        std::optional<RasterScissor> clip, bool require_complete,
                                        bool explicit_clip,
                                        std::optional<StageTextRasterTarget> target,
                                        std::optional<QuadClipMap> clip_map)
{
    if (target)
        clip_map = QuadClipMap::surface(target->viewport, target->extent);
    return submit_ordered_quads(
        *m_render_host, batch, opacity, get_view,
        [this, opacity, clip, require_complete, explicit_clip, target,
         clip_map](const QuadCommand& command, bgfx::ViewId view) {
            const auto scissor = clip_scissor(command.clip, clip, clip_map);
            if (command.clip && scissor->empty())
                return true;
            return submit_quad(command, view, opacity, scissor, require_complete,
                               explicit_clip || command.clip, target);
        },
        [this](bgfx::ViewId view, std::uint32_t merged) {
            m_render_host->record_view(view);
            m_render_host->record_merge(merged);
        },
        clip, clip_map, m_white_texture, m_sampler, m_quad_program, m_output_pipeline_uniform,
        m_active_output_pipeline, require_complete);
}

bool GeometrySubmission::set_quad_buffers(const QuadCommand& command)
{
    constexpr uint16_t indices[] = {0, 1, 2, 0, 2, 3};
    const auto layout = quad_vertex_layout();
    bgfx::TransientVertexBuffer tvb;
    bgfx::TransientIndexBuffer tib;
    if (command.grid) {
        const auto demand = grid_demand(*command.grid);
        if (!demand)
            return false;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
        if (command.editor_wireframe) {
            if (!RenderPassContext::allocate_transient(
                    layout, demand->vertices, grid_line_index_count(*command.grid), tvb, tib))
                return false;
        } else
#endif
            if (const auto* reserved =
                    m_reserved_grids ? m_render_host->direct_grids.take(*command.grid) : nullptr) {
            tvb = reserved->vertices;
            tib = reserved->indices;
        } else if (!RenderPassContext::allocate_transient(layout, demand->vertices, demand->indices,
                                                          tvb, tib))
            return false;
        write_grid_geometry(command, tvb, tib);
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

void GeometrySubmission::submit_screen_batch(const QuadBatch& batch, std::uint16_t view,
                                             float opacity, std::optional<RasterScissor> clip,
                                             const QuadClipMap& clip_map)
{
    m_reserved_grids = true;
    submit_ordered(
        batch, opacity, [view](const QuadCommand&) { return view; }, clip, false, true,
        std::nullopt, clip_map);
    m_reserved_grids = false;
}

std::uint64_t GeometrySubmission::canvas_grid_admission_vertices(std::uint32_t vertices)
{
    const std::uint64_t world = engine_3d_vertex_layout().getStride();
    return (std::uint64_t{vertices} * quad_vertex_layout().getStride() + world - 1) / world;
}

void GeometrySubmission::submit_layers(const QuadBatch& batch, QuadLayerViews views, float opacity,
                                       std::optional<RasterScissor> clip)
{
    submit_ordered(
        batch, opacity,
        [views](const QuadCommand& command) { return views.for_layer(command.layer); }, clip, false,
        false);
}

void GeometrySubmission::submit_ui_batch(const QuadBatch& batch, std::uint16_t view, float opacity,
                                         std::optional<RasterScissor> clip,
                                         std::optional<QuadClipMap> clip_map)
{
    submit_ordered(
        batch, opacity, [view](const QuadCommand&) { return view; }, clip, false, false,
        std::nullopt, clip_map);
}

bool GeometrySubmission::submit_batch(const QuadBatch& batch, std::uint16_t view, float opacity,
                                      std::optional<RasterScissor> clip, bool require_complete,
                                      std::optional<StageTextRasterTarget> target,
                                      MaterialOutputPipeline pipeline)
{
    const auto previous = m_active_output_pipeline;
    m_active_output_pipeline = pipeline;
    const bool ok = submit_ordered(
        batch, opacity, [view](const QuadCommand&) { return view; }, clip, require_complete, true,
        target);
    m_active_output_pipeline = previous;
    return ok;
}

bool GeometrySubmission::submit_world_mesh(std::uint16_t view, const WorldMeshCommand& command,
                                           const WorldMeshBatch& batch, bool outline,
                                           MaterialOutputPipeline output)
{
    if (command.particles)
        return outline || submit_particles(*command.particles, view, command.color.a,
                                           command.blend_mode, command.visual_mask, output,
                                           std::nullopt, BGFX_STATE_DEPTH_TEST_LEQUAL);
    if (command.visual_mask && command.visual_mask->surface) {
        auto resolved = command;
        return resolve_visual_mask(resolved.visual_mask, view) &&
               submit_world_mesh(view, resolved, batch, outline, output);
    }
    if (reject_world_draw(command))
        return false;
    const auto pipeline = world_material_pipeline(m_shader_materials, command);
    if (pipeline.mtoon && !NOVELTEA_ENABLE_MODEL_VRM)
        return false;
    std::vector<RenderSurfaceSamplerBinding> shadow_surfaces;
    std::vector<bgfx::TextureHandle> shadow_textures;
    constexpr std::array<std::string_view, 3> shadow_names{"s_shadowMap0", "s_shadowMap1",
                                                           "s_shadowMap2"};
    if (command.shadows.receive) {
        for (std::size_t i = 0; i < std::min(batch.shadow_maps.size(), shadow_names.size()); ++i) {
            const auto surface = batch.shadow_maps[i].surface;
            auto texture = m_render_host->sampler_texture(surface, view);
            if (!texture)
                return false;
            shadow_surfaces.push_back({shadow_names[i], surface});
            shadow_textures.push_back(texture.value());
        }
    }
    if (command.model) {
#if NOVELTEA_ENABLE_MODEL_3D
        const auto& part = *command.model;
        {
            bgfx::ProgramHandle program{pipeline.mtoon ? m_model_mtoon_program
                                        : part.pbr     ? m_model_pbr_program
                                                       : m_model_program};
            const bgfx::UniformHandle uniform{m_model_uniform};
            const bgfx::TextureHandle texture{command.texture.valid() ? command.texture.handle
                                                                      : m_white_texture};
            if (part.vertices == UINT16_MAX || part.indices == UINT16_MAX)
                return false;
            if (command.material_binding) {
                if (!m_shader_materials || !m_render_host->material_binder)
                    return false;
                auto world = pack_world_material_inputs(batch, command);
                world.mtoon_outline = outline;
                world.uv_transform = part.uv_transform;
                world.uv_rotation = {std::cos(part.rotation), std::sin(part.rotation), 0, 0};
                world.neutral_normal = bgfx::TextureHandle{m_neutral_normal_texture};
                const auto& binding = *command.material_binding;
                PreparedMaterialBindings prepared;
                std::vector<ShaderProgramDiagnostic> diagnostics;
                const auto bound = m_render_host->pass(view).bind_material(
                    *m_shader_materials, binding.material,
                    {.role = ShaderRole::Engine3D,
                     .output_pipeline = output,
                     .occurrence_uniform_overrides = binding.material_uniform_overrides,
                     .occurrence_texture_overrides = binding.material_texture_overrides,
                     .standard_inputs = {.local_pointer = binding.local_pointer,
                                         .local_pointer_state = binding.local_pointer_state},
                     .prepared = &prepared,
                     .engine_3d = &world,
                     .model_slot = &part},
                    shadow_surfaces, std::nullopt, &diagnostics);
                for (const auto& diagnostic : diagnostics)
                    SDL_Log("[renderer] Model material diagnostic: %s: %s",
                            diagnostic.context.c_str(), diagnostic.message.c_str());
                if (!bound || !bound.value().ok)
                    return false;
                program = bound.value().program;
                prepared.bind(&m_render_host->simulations);
            } else if (part.pbr) {
                if (!bgfx::isValid(program))
                    return false;
                if (!m_render_host->material_binder ||
                    !m_render_host->material_binder->bind_model_pbr(
                        command, batch, {m_white_texture}, {m_neutral_normal_texture},
                        shadow_textures, outline))
                    return false;
            } else {
                if (!bgfx::isValid(program) || !bgfx::isValid(uniform) || !bgfx::isValid(texture))
                    return false;
                const auto& uv = part.uv_transform;
                const auto& c = command.color;
                const float data[]{c.r,
                                   c.g,
                                   c.b,
                                   c.a,
                                   uv[0],
                                   uv[1],
                                   uv[2],
                                   uv[3],
                                   std::cos(part.rotation),
                                   std::sin(part.rotation),
                                   static_cast<float>(part.alpha_mode),
                                   part.alpha_cutoff};
                bgfx::setUniform(uniform, data, 3);
                bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, texture);
            }
            if (!command.material_binding &&
                !m_render_host->bind_model_skin(&part, {m_white_texture}))
                return false;
            // Material bindings already set it, and bgfx allows one write per draw.
            if (!command.material_binding)
                set_output_pipeline(output);
            if (outline)
                program = {m_mtoon_outline_program};
            if (!bgfx::isValid(program))
                return false;
            bgfx::setTransform(command.world.data());
            auto state = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_DEPTH_TEST_LEQUAL;
            if (outline || !part.double_sided)
                state |= (core::model_transform_mirrored(command.world) != outline)
                             ? BGFX_STATE_CULL_CCW
                             : BGFX_STATE_CULL_CW;
            if (command.transparent || outline)
                state |=
                    BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
            if (!command.transparent || pipeline.transparent_with_z_write)
                state |= BGFX_STATE_WRITE_Z;
            bgfx::setState(state | BGFX_STATE_MSAA);
            bgfx::setScissor(UINT16_MAX);
            m_render_host->pass(view).submit_model(program, part);
            if (outline)
                m_render_host->record_mtoon_outline();
        }
        return true;
#else
        return false;
#endif
    }
    if (command.hotspot_overlay) {
        std::uint16_t program = UINT16_MAX;
        if (!bind_material_quad(*command.hotspot_overlay, view, program, nullptr))
            return false;
        if (output == MaterialOutputPipeline::LinearHdr)
            program = linear_hotspot_program(*command.hotspot_overlay, program);
        return submit_indexed_world_mesh(*m_render_host, view, command, program,
                                         m_world_surface_program, m_white_texture, m_sampler,
                                         output);
    }
    if (command.text) {
        auto paint = *command.text;
        paint.opacity *= command.color.a;
        paint.linear_hdr = output == MaterialOutputPipeline::LinearHdr;
        auto prepared = m_prepare_text ? m_prepare_text(paint, false, std::nullopt) : std::nullopt;
        if (!prepared)
            return false;
        (*prepared)(view, std::nullopt);
        return true;
    }
    if (command.material_binding) {
        if (!m_shader_materials || !m_render_host->material_binder || command.surface_source)
            return false;
        {
            auto world = pack_world_material_inputs(batch, command);
            world.mtoon_outline = outline;
            if (outline || pipeline.alpha_mode == core::ModelAlphaMode::Blend)
                world.blend_mode = command.blend_mode;
            world.neutral_normal = bgfx::TextureHandle{m_neutral_normal_texture};
            const auto& binding = *command.material_binding;
            PreparedMaterialBindings prepared;
            std::vector<ShaderProgramDiagnostic> diagnostics;
            const auto bound = m_render_host->pass(view).bind_material(
                *m_shader_materials, binding.material,
                {.role = ShaderRole::Engine3D,
                 .output_pipeline = output,
                 .occurrence_uniform_overrides = binding.material_uniform_overrides,
                 .occurrence_texture_overrides = binding.material_texture_overrides,
                 .standard_inputs = {.local_pointer = binding.local_pointer,
                                     .local_pointer_state = binding.local_pointer_state},
                 .prepared = &prepared,
                 .engine_3d = &world},
                shadow_surfaces, std::nullopt, &diagnostics);
            for (const auto& diagnostic : diagnostics)
                SDL_Log("[renderer] material diagnostic: %s: %s", diagnostic.context.c_str(),
                        diagnostic.message.c_str());
            if (!bound || !bound.value().ok || !bound.value().pipeline_state)
                return false;
            constexpr auto cull = BGFX_STATE_CULL_CW | BGFX_STATE_CULL_CCW;
            auto state = *bound.value().pipeline_state;
            // The hull shows only its back, a single-sided surface only its front.
            if (world.mirrored_front && (outline || (state & cull)) &&
                *world.mirrored_front == outline)
                return true;
            prepared.bind(&m_render_host->simulations);
            if (state & BGFX_STATE_BLEND_MASK)
                state = (state & ~BGFX_STATE_BLEND_MASK) |
                        stage_blend_state(command.blend_mode, output);
            if (pipeline.transparent_with_z_write)
                state |= BGFX_STATE_WRITE_Z;
            if (outline) {
                // The hull belongs to the drawable, so it combines the same way.
                state = (state & ~BGFX_STATE_BLEND_MASK) |
                        stage_blend_state(command.blend_mode, output);
                state &= ~cull;
                state |= core::model_transform_mirrored(command.world) ? BGFX_STATE_CULL_CW
                                                                       : BGFX_STATE_CULL_CCW;
            }
            if (world.mirrored_front)
                state &= ~cull;
            auto program = outline ? m_mtoon_outline_program : bound.value().program.idx;
            if (command.deformation) {
                auto resolved = resolve_material_shader_program(
                    *m_shader_materials, binding.material,
                    m_render_host->shader_program_cache->active_variant());
                if (!resolved.program)
                    return false;
                program = outline
                              ? deformed_system_program("deformed_engine_3d_mtoon_outline",
                                                        "engine_3d_mtoon_outline")
                              : deformed_world_program("deformed_engine_3d",
                                                       std::move(resolved.program->fragment.path));
            }
            if (!submit_indexed_world_mesh(*m_render_host, view, command, program,
                                           m_world_surface_program, m_white_texture, m_sampler,
                                           output, state, true))
                return false;
            if (outline)
                m_render_host->record_mtoon_outline();
        }
        return true;
    }
    // An opaque draw ignores its Blend Mode, so its source keeps values above one.
    const auto set_output = [&](const WorldMeshCommand& draw) {
        set_output_pipeline(output, false,
                            draw.transparent ? draw.blend_mode
                                             : stage_node_registry::default_blend_mode);
    };
    if (command.primitive_mesh && !command.surface_source) {
        const bgfx::TextureHandle texture{command.texture.valid() ? command.texture.handle
                                                                  : m_white_texture};
        if (!m_render_host->material_binder ||
            !m_render_host->material_binder->bind_unmaterialed_world_mesh(command, texture))
            return false;
        if (command.deformation ? !set_world_deformation(command, false)
                                : !m_render_host->bind_model_skin(nullptr, {m_white_texture}))
            return false;
        set_output(command);
        const auto program = command.deformation
                                 ? deformed_system_program("deformed_engine_3d", "engine_3d_unlit")
                                 : m_engine_3d_unlit_program;
        return submit_indexed_world_mesh(*m_render_host, view, command, program,
                                         m_world_surface_program, m_white_texture, m_sampler,
                                         output, std::nullopt, true);
    }
    const auto submit = [&](const WorldMeshCommand& draw) {
        set_output(draw);
        if (draw.deformation && !set_world_deformation(draw, draw.surface_source.has_value()))
            return false;
        if (!draw.color_matrix && !draw.visual_mask && !draw.emission)
            return submit_indexed_world_mesh(
                *m_render_host, view, draw,
                draw.deformation ? deformed_system_program("deformed_world_mesh", "world_mesh")
                                 : m_world_mesh_program,
                draw.deformation ? deformed_system_program("deformed_world_mesh", "world_surface")
                                 : m_world_surface_program,
                m_white_texture, m_sampler, output);
        set_color_grade(draw.color_matrix, !command.transparent, draw.surface_source.has_value());
        set_emission(draw.emission,
                     draw.surface_source ? RenderHost::surface_uv(draw.uv) : draw.uv);
        bgfx::setTexture(effect_video_alpha_stage, bgfx::UniformHandle{m_video_alpha_sampler},
                         bgfx::TextureHandle{m_white_texture});
        if (draw.visual_mask &&
            !set_visual_mask(*draw.visual_mask,
                             draw.surface_source ? RenderHost::surface_uv(draw.uv) : draw.uv))
            return false;
        auto program = draw.visual_mask ? m_masked_world_mesh_program : m_graded_world_mesh_program;
        if (draw.deformation)
            program =
                draw.visual_mask
                    ? deformed_system_program("deformed_masked_world_mesh", "masked_world_mesh")
                    : deformed_system_program("deformed_world_mesh", "graded_world_mesh");
        return submit_indexed_world_mesh(*m_render_host, view, draw, program, program,
                                         m_white_texture, m_sampler, output);
    };
    if (command.surface_source && !command.transparent) {
        // A surface image can have transparent pixels. An opaque mesh stays solid by drawing
        // black first, then the image over it at the same depth.
        auto backing = command;
        backing.surface_source.reset();
        backing.texture = {};
        backing.color = {0, 0, 0, 1};
        backing.color_matrix.reset();
        backing.emission.reset();
        auto image = command;
        image.transparent = true;
        return submit(backing) && submit(image);
    }
    return submit(command);
}

void GeometrySubmission::set_emission(const std::optional<EmissionDraw>& emission, Rect uv,
                                      PreparedMaterialBindings* prepared) const
{
    const auto values = pack_emission(emission, uv);
    const bgfx::UniformHandle uniform{m_emission_uniform}, sampler{m_emission_sampler};
    const bgfx::TextureHandle texture{emission && emission->mask ? emission->mask->handle
                                                                 : m_white_texture};
    const auto flags =
        static_cast<std::uint32_t>(bgfx_sampler_flags(MaterialTextureSampler::ClampLinear));
    if (prepared) {
        auto& binding = prepared->renderer_uniforms.emplace_back(
            PreparedMaterialBindings::RendererUniform{.handle = uniform, .count = 3});
        std::ranges::copy(values, binding.value.begin());
        prepared->samplers.push_back({emission_mask_stage, sampler, texture, flags});
    } else {
        bgfx::setUniform(uniform, values.data(), 3);
        bgfx::setTexture(emission_mask_stage, sampler, texture, flags);
    }
}

void GeometrySubmission::set_color_grade(const std::optional<core::ColorMatrix>& matrix,
                                         bool keep_alpha, bool premultiplied_source) const
{
    const auto values = pack_color_grade(matrix, keep_alpha, 1, premultiplied_source);
    bgfx::setUniform(bgfx::UniformHandle{m_color_grade_uniform}, values.data(), 6);
}

bool GeometrySubmission::resolve_visual_mask(std::optional<VisualMaskDraw>& mask,
                                             std::uint16_t view) const
{
    if (!mask || !mask->surface)
        return true;
    const auto sampled = m_render_host->sampler_texture(*mask->surface, view);
    if (!sampled)
        return false;
    mask->texture = Texture{sampled.value().idx};
    mask->surface.reset();
    // Rows address the logical top-left image, whatever origin the backend uses.
    const auto uv = RenderHost::surface_uv({0, 0, 1, 1});
    for (auto& value : mask->u)
        value *= uv.width;
    for (auto& value : mask->v)
        value *= uv.height;
    mask->u[2] += uv.x;
    mask->v[2] += uv.y;
    return true;
}

bool GeometrySubmission::set_visual_mask(const VisualMaskDraw& mask, Rect uv) const
{
    const bgfx::TextureHandle texture{mask.texture.handle};
    if (!mask.texture.valid() || !bgfx::isValid(texture))
        return false;
    const auto values = pack_visual_mask(mask, uv);
    bgfx::setUniform(bgfx::UniformHandle{m_visual_mask_uniform}, values.data(), 5);
    bgfx::setTexture(canvas_visual_mask_stage, bgfx::UniformHandle{m_visual_mask_sampler}, texture,
                     bgfx_sampler_flags(MaterialTextureSampler::ClampLinear));
    return true;
}

const EffectRejection* GeometrySubmission::reject_quad_effects(const QuadCommand& command) noexcept
{
    if (!command.emission && !command.color_matrix && !command.visual_mask)
        return nullptr;
    if (command.emission && command.emission->mask && !command.emission->mask->valid())
        return &emission_mask_missing;
    const auto* caps = bgfx::getCaps();
    if (command.visual_mask &&
        (!caps || caps->limits.maxTextureSamplers <= canvas_visual_mask_stage))
        return &visual_mask_sampler_limit;
    if (!caps || caps->limits.maxTextureSamplers <= effect_video_alpha_stage)
        return &effect_sampler_limit;
    return nullptr;
}

// The pinned bgfx GL backend leaves TEXTURE_VERTEX unset, but GL 3.3 and GLES 3.0 both guarantee
// vertex access to filtered RGBA8.
bool GeometrySubmission::supports_deformation_weights(const bgfx::Caps& caps) noexcept
{
    const auto format = caps.formats[bgfx::TextureFormat::RGBA8];
    const bool gl = caps.rendererType == bgfx::RendererType::OpenGL ||
                    caps.rendererType == bgfx::RendererType::OpenGLES;
    return caps.limits.maxTextureSamplers > canvas_deform_weights_stage &&
           (format & BGFX_CAPS_FORMAT_TEXTURE_2D) &&
           (gl || (format & BGFX_CAPS_FORMAT_TEXTURE_VERTEX));
}

const EffectRejection* GeometrySubmission::reject_deformation(const QuadCommand& command) const
{
    if (!command.deformation)
        return nullptr;
    if (!command.grid)
        return &deformation_grid_missing;
    if (command.deformation->weighted) {
        const auto& weights = command.deformation->weights;
        if (!weights.valid() || !bgfx::isValid(bgfx::TextureHandle{weights.handle}))
            return &deformation_weights_missing;
        const auto* caps = bgfx::getCaps();
        if (!caps || !supports_deformation_weights(*caps))
            return &deformation_weights_unsupported;
    }
    if (command.material.valid() &&
        !(m_shader_materials && m_render_host->shader_program_cache &&
          material_accepts_deformation(*m_shader_materials, command.material,
                                       m_render_host->shader_program_cache->active_variant())))
        return &deformation_custom_vertex;
    return nullptr;
}

void GeometrySubmission::set_deformation(const DeformationUniform& values,
                                         bgfx::TextureHandle weights) const
{
    bgfx::setUniform(bgfx::UniformHandle{m_deformation_uniform}, values.data(),
                     deformation_uniform_count);
    if (bgfx::isValid(weights))
        bgfx::setTexture(canvas_deform_weights_stage, bgfx::UniformHandle{m_deformation_sampler},
                         weights, bgfx_sampler_flags(MaterialTextureSampler::ClampLinear));
}

const EffectRejection* GeometrySubmission::reject_world_draw(const WorldMeshCommand& command) const
{
    const auto* caps = bgfx::getCaps();
    if (!caps)
        return &world_sampler_limit;
    if (command.emission && (command.material_binding || command.model || command.text))
        return &emission_custom_fragment;
    if (command.emission && command.emission->mask && !command.emission->mask->valid())
        return &emission_mask_missing;
    const std::string_view variant = m_render_host->shader_program_cache
                                         ? m_render_host->shader_program_cache->active_variant()
                                         : std::string_view{};
    if (command.deformation) {
        if (!command.grid || !std::holds_alternative<Rect>(command.shape))
            return &deformation_grid_missing;
        if (command.deformation->weighted &&
            (!command.deformation->weights.valid() ||
             !bgfx::isValid(bgfx::TextureHandle{command.deformation->weights.handle})))
            return &deformation_weights_missing;
        // World programs always sample the influence, so even an unweighted draw needs it.
        if (!supports_deformation_weights(*caps))
            return &deformation_weights_unsupported;
        if (command.material_binding &&
            !(m_shader_materials &&
              material_accepts_deformation(*m_shader_materials, command.material_binding->material,
                                           variant, true)))
            return &world_deformation_custom_vertex;
    }
    // Most devices have sixteen, the portable ceiling, so they skip resolving the Material.
    if (caps->limits.maxTextureSamplers <= world_vertex_data_stage &&
        caps->limits.maxTextureSamplers <
            required_world_samplers(command, m_shader_materials, variant))
        return &world_sampler_limit;
    return nullptr;
}

bool GeometrySubmission::set_world_deformation(const WorldMeshCommand& command,
                                               bool samples_surface) const
{
    const auto values = pack_world_deformation(
        command, samples_surface ? RenderHost::surface_uv(command.uv) : command.uv);
    if (!values || !bgfx::isValid(bgfx::UniformHandle{m_deformation_grid_uniform}))
        return false;
    set_deformation(values->deform, bgfx::TextureHandle{command.deformation->weighted
                                                            ? command.deformation->weights.handle
                                                            : m_white_texture});
    bgfx::setUniform(bgfx::UniformHandle{m_deformation_grid_uniform}, values->grid.data());
    return true;
}

std::uint16_t GeometrySubmission::deformed_world_program(std::string_view vertex,
                                                         std::string fragment) const
{
    if (!m_render_host->shader_program_cache)
        return UINT16_MAX;
    ShaderProgramResolution resolution;
    resolution.key.variant = m_render_host->shader_program_cache->active_variant();
    resolution.vertex.path =
        "system:/shaders/bgfx/" + resolution.key.variant + "/" + std::string(vertex) + ".vs.bin";
    resolution.fragment.path = std::move(fragment);
    return m_render_host->shader_program_cache->load_program(resolution).idx;
}

std::uint16_t GeometrySubmission::deformed_system_program(std::string_view vertex,
                                                          std::string_view fragment) const
{
    if (!m_render_host->shader_program_cache)
        return UINT16_MAX;
    return deformed_world_program(
        vertex, "system:/shaders/bgfx/" +
                    std::string(m_render_host->shader_program_cache->active_variant()) + "/" +
                    std::string(fragment) + ".fs.bin");
}

std::uint16_t GeometrySubmission::linear_hotspot_program(const QuadCommand& highlight,
                                                         std::uint16_t program) const
{
    if (program == m_hotspot_alpha_program)
        return deformed_system_program("hotspot_alpha", "hotspot_alpha_linear");
    if (program == m_hotspot_custom_program)
        return deformed_system_program("hotspot_custom", "hotspot_custom_linear");
    if (!m_shader_materials || !m_render_host->shader_program_cache)
        return program;
    const auto resolved =
        resolve_material_shader_program(*m_shader_materials, highlight.material,
                                        m_render_host->shader_program_cache->active_variant());
    if (!resolved.program || !resolved.program->fragment.path.starts_with("system:/shaders/bgfx/"))
        return program;
    if (resolved.program->fragment.path.ends_with("/hotspot_alpha.fs.bin"))
        return deformed_system_program("hotspot_alpha", "hotspot_alpha_linear");
    if (resolved.program->fragment.path.ends_with("/hotspot_custom.fs.bin"))
        return deformed_system_program("hotspot_custom", "hotspot_custom_linear");
    return program;
}

std::uint16_t GeometrySubmission::deformed_program(const DeformationDraw& draw,
                                                   ShaderProgramResolution resolution) const
{
    if (!m_render_host->shader_program_cache)
        return UINT16_MAX;
    resolution.key.variant = m_render_host->shader_program_cache->active_variant();
    resolution.vertex.path = "system:/shaders/bgfx/" + resolution.key.variant +
                             (draw.weighted ? "/weighted_quad.vs.bin" : "/deformed_quad.vs.bin");
    return m_render_host->shader_program_cache->load_program(resolution).idx;
}

std::uint16_t GeometrySubmission::effect_quad_program(const QuadCommand& command,
                                                      std::uint16_t ordinary) const
{
    const auto program = command.visual_mask                          ? m_masked_quad_program
                         : (command.color_matrix || command.emission) ? m_graded_quad_program
                                                                      : ordinary;
    if (!command.deformation || !m_render_host->shader_program_cache)
        return program;
    if (command.visual_mask && command.visual_mask->canvas_local)
        return deformed_system_program(command.deformation->weighted ? "weighted_masked_quad"
                                                                     : "deformed_masked_quad",
                                       "masked_world_mesh");
    const char* fragment = program == m_masked_quad_program          ? "masked_quad"
                           : program == m_graded_quad_program        ? "graded_quad"
                           : program == m_premultiplied_quad_program ? "premultiplied_quad"
                           : program == m_video_alpha_program        ? "video_alpha"
                                                                     : "quad";
    ShaderProgramResolution resolution;
    resolution.fragment.path = std::string("system:/shaders/bgfx/") +
                               m_render_host->shader_program_cache->active_variant() + "/" +
                               fragment + ".fs.bin";
    return deformed_program(*command.deformation, std::move(resolution));
}

bool GeometrySubmission::accepts_fragment_effects(const MaterialId& material, bool world) const
{
    return m_shader_materials && m_render_host->shader_program_cache &&
           material_accepts_fragment_effects(*m_shader_materials, material,
                                             m_render_host->shader_program_cache->active_variant(),
                                             world);
}

bool GeometrySubmission::accepts_hdr_output(const MaterialId& material) const
{
    if (!m_shader_materials)
        return false;
    const auto* definition = find_material(*m_shader_materials, material);
    return definition && definition->shader_output == MaterialShaderOutput::SdrAndLinearHdr;
}

bool GeometrySubmission::ensure_hdr_resolve(bool bloom)
{
    if (!m_assets || !bgfx::isValid(bgfx::UniformHandle{m_output_pipeline_uniform}))
        return false;
    const BgfxShaderLoader loader(*m_assets);
    const auto load = [&](std::uint16_t& program, SystemShader shader) {
        if (program == UINT16_MAX)
            program = loader.load_program(shader).idx;
    };
    if (m_hdr_resolve_uniform == UINT16_MAX)
        m_hdr_resolve_uniform = bgfx::createUniform("u_hdrResolve", bgfx::UniformType::Vec4).idx;
    if (m_hdr_resolve_uniform == UINT16_MAX)
        return false;
    if (!bloom) {
        load(m_hdr_resolve_program, SystemShader::HdrResolve);
        return bgfx::isValid(bgfx::ProgramHandle{m_hdr_resolve_program});
    }
    load(m_bloom_extract_program, SystemShader::BloomExtract);
    load(m_bloom_down_program, SystemShader::BloomDown);
    load(m_bloom_up_program, SystemShader::BloomUp);
    load(m_bloom_resolve_program, SystemShader::BloomResolve);
    if (m_bloom_uniform == UINT16_MAX)
        m_bloom_uniform = bgfx::createUniform("u_bloom", bgfx::UniformType::Vec4, 2).idx;
    if (m_bloom_sampler == UINT16_MAX)
        m_bloom_sampler = bgfx::createUniform("s_bloom", bgfx::UniformType::Sampler).idx;
    return std::ranges::all_of(
               std::array{m_bloom_extract_program, m_bloom_down_program, m_bloom_up_program,
                          m_bloom_resolve_program},
               [](auto program) { return bgfx::isValid(bgfx::ProgramHandle{program}); }) &&
           bgfx::isValid(bgfx::UniformHandle{m_bloom_uniform}) &&
           bgfx::isValid(bgfx::UniformHandle{m_bloom_sampler});
}

void GeometrySubmission::set_output_pipeline(MaterialOutputPipeline pipeline, bool linear_texture,
                                             stage_node_registry::BlendMode mode) const
{
    if (!bgfx::isValid(bgfx::UniformHandle{m_output_pipeline_uniform}))
        return;
    const auto value = pack_output_pipeline(pipeline, linear_texture, mode);
    bgfx::setUniform(bgfx::UniformHandle{m_output_pipeline_uniform}, value.data());
}

bool GeometrySubmission::shadow_ready() const noexcept
{
    return bgfx::isValid(bgfx::ProgramHandle{m_shadow_opaque_program}) &&
           bgfx::isValid(bgfx::ProgramHandle{m_shadow_mask_program}) &&
           std::ranges::all_of(m_shadow_uniforms, [](auto handle) {
               return bgfx::isValid(bgfx::UniformHandle{handle});
           });
}

bool GeometrySubmission::submit_shadow_caster(std::uint16_t view, const WorldMeshCommand& command,
                                              const core::CameraMatrices& light)
{
    if (!command.shadows.cast || command.transparent || command.text || command.particles ||
        command.hotspot_overlay)
        return true;
    bool mask = false;
    bool double_sided = true;
    float cutoff = .5f;
    std::array<float, 4> uv{0, 0, 1, 1}, rotation{1, 0, 0, 0}, base{1, 1, 1, 1};
    auto texture = bgfx::TextureHandle{m_white_texture};
    if (command.model) {
        const auto& part = *command.model;
        if (part.alpha_mode == core::ModelAlphaMode::Blend)
            return true;
        mask = part.alpha_mode == core::ModelAlphaMode::Mask;
        cutoff = part.alpha_cutoff;
        double_sided = part.double_sided;
        uv = part.uv_transform;
        rotation = {std::cos(part.rotation), std::sin(part.rotation), 0, 0};
        base = {command.color.r, command.color.g, command.color.b, command.color.a};
        if (command.texture.valid())
            texture = {command.texture.handle};
        if (part.pbr && part.pbr->textures[0].valid())
            texture = {part.pbr->textures[0].handle};
    }
    PreparedMaterialBindings prepared;
    if (command.material_binding) {
        if (!m_shader_materials || !m_render_host->material_binder ||
            !m_render_host->shader_program_cache)
            return false;
        const auto& binding = *command.material_binding;
        const auto* material = find_material(*m_shader_materials, binding.material);
        if (!material)
            return false;
        const auto resolved =
            resolve_material_shader_program(*m_shader_materials, binding.material,
                                            m_render_host->shader_program_cache->active_variant());
        if (!resolved.program)
            return false;
        const auto* vertex = find_shader(*m_shader_materials, resolved.program->key.vertex_shader);
        if (vertex && std::ranges::any_of(vertex->stages, [](const auto& stage) {
                return stage.stage == noveltea::ShaderStage::Vertex && !stage.source.empty() &&
                       stage.source.path != "engine:/world/vs_engine_3d.sc";
            })) {
            if (m_warned_shadow_vertices.insert(binding.material.string()).second)
                SDL_LogWarn(
                    SDL_LOG_CATEGORY_APPLICATION,
                    "[stage.shadow_custom_vertex] Custom vertex material cannot cast shadows");
            return true;
        }
        if (!command.model) {
            if (material->alpha_mode == MaterialAlphaMode::Blend)
                return true;
            mask = material->alpha_mode == MaterialAlphaMode::Mask;
            cutoff = material->alpha_cutoff;
            double_sided = material->double_sided;
        }
        if (mask) {
            Engine3DMaterialInputs world;
            world.world_transform = command.world;
            world.uv_transform = uv;
            world.uv_rotation = rotation;
            world.neutral_normal = {m_neutral_normal_texture};
            const auto bound = m_render_host->pass(view).bind_material(
                *m_shader_materials, binding.material,
                {.role = ShaderRole::Engine3D,
                 .occurrence_uniform_overrides = binding.material_uniform_overrides,
                 .occurrence_texture_overrides = binding.material_texture_overrides,
                 .standard_inputs = {.local_pointer = binding.local_pointer,
                                     .local_pointer_state = binding.local_pointer_state},
                 .prepared = &prepared,
                 .engine_3d = &world,
                 .model_slot = command.model ? &*command.model : nullptr},
                {}, std::nullopt);
            if (!bound || !bound.value().ok)
                return false;
        }
    }
    if (const auto front = mirrored_plane_front(command, light); front && !double_sided) {
        if (!*front)
            return true;
        double_sided = true;
    }
    if (!shadow_ready())
        return false;
    auto program = mask ? m_shadow_mask_program : m_shadow_opaque_program;
    if (command.deformation) {
        if (reject_world_draw(command))
            return false;
        program =
            deformed_system_program("deformed_world_mesh", mask ? "shadow_mask" : "shadow_opaque");
    }
    if (mask) {
        // The Material binder resolved the same alpha inputs used by the
        // color pass. Transfer only those inputs: binding its entire packet
        // would overwrite uniforms already set for the depth program and
        // bind unrelated receiver samplers.
        auto sampler_flags = UINT32_MAX;
        const auto factor = std::ranges::find_if(prepared.uniforms, [&](const auto& item) {
            return item.handle.idx == m_shadow_uniforms[2];
        });
        if (factor != prepared.uniforms.end())
            base = factor->value;
        const auto sampler = std::ranges::find_if(prepared.samplers, [&](const auto& item) {
            return item.handle.idx == m_shadow_uniforms[4];
        });
        if (sampler != prepared.samplers.end()) {
            texture = sampler->texture;
            sampler_flags = sampler->flags;
        }
        const std::array<float, 4> alpha{1, cutoff, 0, 0};
        bgfx::setUniform(bgfx::UniformHandle{m_shadow_uniforms[0]}, uv.data());
        bgfx::setUniform(bgfx::UniformHandle{m_shadow_uniforms[1]}, rotation.data());
        bgfx::setUniform(bgfx::UniformHandle{m_shadow_uniforms[2]}, base.data());
        bgfx::setUniform(bgfx::UniformHandle{m_shadow_uniforms[3]}, alpha.data());
        bgfx::setTexture(0, bgfx::UniformHandle{m_shadow_uniforms[4]}, texture, sampler_flags);
    }
    auto state = BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LEQUAL;
    if (!double_sided)
        state |=
            engine_3d_transform_mirrored(command.world) ? BGFX_STATE_CULL_CCW : BGFX_STATE_CULL_CW;
    // Depth ignores the surface image, so its vertices carry the plain UVs.
    if (command.deformation ? !set_world_deformation(command, false)
                            : !m_render_host->bind_model_skin(
                                  command.model ? &*command.model : nullptr, {m_white_texture}))
        return false;
    if (command.model) {
#if NOVELTEA_ENABLE_MODEL_3D
        const auto& part = *command.model;
        if (part.vertices == UINT16_MAX || part.indices == UINT16_MAX)
            return false;
        bgfx::setTransform(command.world.data());
        bgfx::setState(state);
        bgfx::setScissor(UINT16_MAX);
        m_render_host->pass(view).submit_model({program}, part);
        return true;
#else
        return false;
#endif
    }
    // Shadow views run before surface producers, and depth needs no image.
    auto caster = command;
    caster.surface_source.reset();
    return submit_indexed_world_mesh(*m_render_host, view, caster, program, program,
                                     m_white_texture, m_sampler, MaterialOutputPipeline::Sdr, state,
                                     true);
}

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
bool GeometrySubmission::editor_outline_ready() const noexcept
{
    return bgfx::isValid(bgfx::ProgramHandle{m_editor_mask_program}) &&
           bgfx::isValid(bgfx::ProgramHandle{m_editor_model_mask_program}) &&
           bgfx::isValid(bgfx::ProgramHandle{m_editor_outline_program}) &&
           bgfx::isValid(bgfx::ProgramHandle{m_editor_bounds_program}) &&
           bgfx::isValid(bgfx::UniformHandle{m_editor_bounds_sampler}) &&
           bgfx::isValid(bgfx::UniformHandle{m_editor_outline_colors}) &&
           bgfx::isValid(bgfx::UniformHandle{m_editor_mask_uniform}) &&
           bgfx::isValid(bgfx::UniformHandle{m_editor_outline_uniform});
}

bool GeometrySubmission::submit_editor_outline_geometry(std::uint16_t view,
                                                        const WorldMeshCommand& command,
                                                        std::uint64_t state)
{
    if (command.model) {
#if NOVELTEA_ENABLE_MODEL_3D
        const auto& part = *command.model;
        auto texture =
            bgfx::TextureHandle{command.texture.valid() ? command.texture.handle : m_white_texture};
        if (part.pbr && part.pbr->textures[0].valid())
            texture = {part.pbr->textures[0].handle};
        if (part.vertices == UINT16_MAX || part.indices == UINT16_MAX || !bgfx::isValid(texture) ||
            !m_render_host->bind_model_skin(&part, {m_white_texture}))
            return false;
        const auto& uv = part.uv_transform;
        const auto& c = command.color;
        const float data[]{c.r,
                           c.g,
                           c.b,
                           c.a,
                           uv[0],
                           uv[1],
                           uv[2],
                           uv[3],
                           std::cos(part.rotation),
                           std::sin(part.rotation),
                           static_cast<float>(part.alpha_mode),
                           part.alpha_cutoff};
        bgfx::setUniform(bgfx::UniformHandle{m_model_uniform}, data, 3);
        bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, texture);
        if (!part.double_sided)
            state |= core::model_transform_mirrored(command.world) ? BGFX_STATE_CULL_CCW
                                                                   : BGFX_STATE_CULL_CW;
        bgfx::setTransform(command.world.data());
        bgfx::setState(state);
        bgfx::setScissor(UINT16_MAX);
        m_render_host->pass(view).submit_model({m_editor_model_mask_program}, part);
        return true;
#else
        return false;
#endif
    }
    auto program = m_editor_mask_program;
    if (command.deformation) {
        if (reject_world_draw(command) ||
            !set_world_deformation(command, command.surface_source.has_value()))
            return false;
        program = deformed_world_program(
            "deformed_world_mesh",
            "system:/editor-viewport/shaders/bgfx/" +
                std::string(m_render_host->shader_program_cache->active_variant()) +
                "/editor_outline_mask.fs.bin");
    }
    return submit_indexed_world_mesh(*m_render_host, view, command, program, program,
                                     m_white_texture, m_sampler, MaterialOutputPipeline::Sdr,
                                     state);
}

bool GeometrySubmission::submit_editor_outline_depth(std::uint16_t view,
                                                     const WorldMeshCommand& command)
{
    // Color writes are disabled. The negative marker selects a coverage
    // threshold for blended geometry: solid texels occlude, holes and faint
    // translucency do not. Opaque geometry uses the silhouette threshold.
    const float channels[4]{command.transparent ? -1.f : 0.f, 0, 0, 0};
    bgfx::setUniform(bgfx::UniformHandle{m_editor_mask_uniform}, channels);
    return submit_editor_outline_geometry(view, command,
                                          BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LEQUAL);
}

bool GeometrySubmission::submit_editor_inspection_grid(std::uint16_t view,
                                                       const WorldMeshCommand& command)
{
    const float channels[4]{-2.f, 0, 0, 0};
    bgfx::setUniform(bgfx::UniformHandle{m_editor_mask_uniform}, channels);
    return submit_editor_outline_geometry(
        view, command,
        BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_PT_LINES |
            BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ONE) |
            BGFX_STATE_BLEND_EQUATION(BGFX_STATE_BLEND_EQUATION_MAX));
}

bool GeometrySubmission::submit_editor_outline_mask(std::uint16_t view,
                                                    const WorldMeshCommand& command,
                                                    const EditorWorldOutlineTarget& target,
                                                    bool occluded)
{
    float channels[4]{};
    channels[(target.read_only ? 2 : 0) + (occluded ? 1 : 0)] =
        target.selected ? (target.hovered ? 1.0f : .8f) : .45f;
    bgfx::setUniform(bgfx::UniformHandle{m_editor_mask_uniform}, channels);
    const std::uint64_t state =
        BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
        (occluded ? BGFX_STATE_DEPTH_TEST_GREATER : BGFX_STATE_DEPTH_TEST_LEQUAL) |
        BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ONE) |
        BGFX_STATE_BLEND_EQUATION(BGFX_STATE_BLEND_EQUATION_MAX);
    return submit_editor_outline_geometry(view, command, state);
}

bool GeometrySubmission::submit_editor_bounds(std::uint16_t view,
                                              std::span<const EditorWorldBoundsEdge> edges,
                                              bool occluded)
{
    if (edges.empty())
        return true;
    if (edges.size() > UINT16_MAX / 2)
        return false;
    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Normal, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Float)
        .end();
    bgfx::TransientVertexBuffer vertices;
    bgfx::TransientIndexBuffer indices;
    const auto count = static_cast<std::uint32_t>(edges.size() * 2);
    if (!RenderPassContext::allocate_transient(layout, count, count, vertices, indices))
        return false;
    std::uint16_t index = 0;
    for (const auto& edge : edges) {
        const Color color = edge.read_only ? (occluded ? Color{0, 0, 0, 1} : Color{0, 0, 1, 0})
                                           : (occluded ? Color{0, 1, 0, 0} : Color{1, 0, 0, 0});
        for (const auto point : {edge.a, edge.b}) {
            const EditorGizmoVertex vertex{point, {0, 0, 1}, color};
            std::memcpy(vertices.data + index * sizeof(vertex), &vertex, sizeof(vertex));
            std::memcpy(indices.data + index * sizeof(index), &index, sizeof(index));
            ++index;
        }
    }
    bgfx::setTransform(core::identity_matrix.data());
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_PT_LINES |
                   (occluded ? BGFX_STATE_DEPTH_TEST_GREATER : BGFX_STATE_DEPTH_TEST_LEQUAL) |
                   BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ONE) |
                   BGFX_STATE_BLEND_EQUATION(BGFX_STATE_BLEND_EQUATION_MAX));
    m_render_host->pass(view).submit_transient(bgfx::ProgramHandle{m_editor_bounds_program},
                                               vertices, indices);
    return true;
}

void GeometrySubmission::submit_editor_outline_composite(std::uint16_t view, std::uint16_t texture,
                                                         std::uint16_t bounds, Vec2 texel_step,
                                                         Vec2 border_step,
                                                         const WorldSelectionStyle& style,
                                                         const PreparedQuadGeometry& geometry,
                                                         RasterScissor clip)
{
    const float step[4]{texel_step.x, texel_step.y, border_step.x, border_step.y};
    const float colors[8]{style.editable.r,  style.editable.g,
                          style.editable.b,  style.mode == EditorSelectionStyle::Both ? .55f : .95f,
                          style.read_only.r, style.read_only.g,
                          style.read_only.b, style.occluded_bounds ? 1.f : 0.f};
    bgfx::setUniform(bgfx::UniformHandle{m_editor_outline_uniform}, step);
    bgfx::setUniform(bgfx::UniformHandle{m_editor_outline_colors}, colors, 2);
    bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, bgfx::TextureHandle{texture},
                     BGFX_SAMPLER_POINT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
    bgfx::setTexture(1, bgfx::UniformHandle{m_editor_bounds_sampler}, bgfx::TextureHandle{bounds},
                     BGFX_SAMPLER_POINT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
    bgfx::setScissor(static_cast<std::uint16_t>(clip.x), static_cast<std::uint16_t>(clip.y),
                     static_cast<std::uint16_t>(clip.width),
                     static_cast<std::uint16_t>(clip.height));
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                   BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));
    m_render_host->pass(view).submit_transient(bgfx::ProgramHandle{m_editor_outline_program},
                                               geometry.vertices, geometry.indices);
}

void GeometrySubmission::submit_editor_grid(std::uint16_t view, Rect viewport, RasterScissor clip,
                                            const core::CameraMatrices& camera)
{
    if (clip.empty() || !bgfx::isValid(bgfx::ProgramHandle{m_editor_grid_program}))
        return;
    auto rotation = core::inverse_affine(camera.view);
    if (!rotation)
        return;
    const auto& p = camera.projection;
    const bool perspective = p[11] != 0;
    const float eye[4]{(*rotation)[12], (*rotation)[13], (*rotation)[14], perspective ? 1.f : 0.f};
    (*rotation)[12] = (*rotation)[13] = (*rotation)[14] = 0;
    const float lens[4]{1 / p[0], 1 / p[5], 0, 0};
    QuadCommand quad;
    quad.rect = viewport;
    PreparedQuadGeometry geometry;
    if (!prepare_promotion(quad, geometry))
        return;
    bgfx::setUniform(bgfx::UniformHandle{m_editor_grid_rotation}, rotation->data());
    bgfx::setUniform(bgfx::UniformHandle{m_editor_grid_camera}, eye);
    bgfx::setUniform(bgfx::UniformHandle{m_editor_grid_lens}, lens);
    bgfx::setScissor(static_cast<std::uint16_t>(clip.x), static_cast<std::uint16_t>(clip.y),
                     static_cast<std::uint16_t>(clip.width),
                     static_cast<std::uint16_t>(clip.height));
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                   BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));
    m_render_host->pass(view).submit_transient(bgfx::ProgramHandle{m_editor_grid_program},
                                               geometry.vertices, geometry.indices);
}
#endif

static bool prepare_quad_geometry(const QuadCommand& command, PreparedQuadGeometry& geometry)
{
    if (!RenderPassContext::allocate_transient(quad_vertex_layout(), 4, 6, geometry.vertices,
                                               geometry.indices))
        return false;
    write_quad_vertices(command, 1.0f, reinterpret_cast<QuadVertex*>(geometry.vertices.data));
    constexpr std::uint16_t indices[]{0, 1, 2, 0, 2, 3};
    std::memcpy(geometry.indices.data, indices, sizeof(indices));
    return true;
}

bool GeometrySubmission::prepare_promotion(const QuadCommand& command,
                                           PreparedQuadGeometry& geometry)
{
    return bgfx::isValid(bgfx::ProgramHandle{m_premultiplied_quad_program}) &&
           prepare_quad_geometry(command, geometry);
}

bool GeometrySubmission::bind_straight_quad(const QuadCommand& command,
                                            bgfx::ProgramHandle& program,
                                            PreparedMaterialBindings& bindings) const
{
    program = bgfx::ProgramHandle{m_quad_program};
    const bgfx::UniformHandle sampler{m_sampler};
    if (!bgfx::isValid(program) || !bgfx::isValid(sampler) || !command.texture.valid())
        return false;
    bindings.samplers.push_back(
        {0, sampler, bgfx::TextureHandle{command.texture.handle},
         static_cast<std::uint32_t>(bgfx_sampler_flags(command.texture_sampler))});
    return true;
}

bool GeometrySubmission::bind_resident_promotion(const QuadCommand& command) const
{
    return bgfx::isValid(bgfx::ProgramHandle{m_premultiplied_quad_program}) &&
           m_render_host->bind_surface_quad(command);
}

void GeometrySubmission::submit_promotion(std::uint16_t view, std::uint16_t texture,
                                          const PreparedQuadGeometry* geometry)
{
    set_output_pipeline(MaterialOutputPipeline::Sdr);
    bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, bgfx::TextureHandle{texture});
    bgfx::setScissor(UINT16_MAX);
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
    const auto program = bgfx::ProgramHandle{m_premultiplied_quad_program};
    if (geometry)
        m_render_host->pass(view).submit_transient(program, geometry->vertices, geometry->indices);
    else
        m_render_host->pass(view).submit(program);
}

static float tone_mapping_mode(core::ToneMapping curve) noexcept
{
    return curve == core::ToneMapping::Aces       ? 0.0f
           : curve == core::ToneMapping::Reinhard ? 1.0f
                                                  : 2.0f;
}

void GeometrySubmission::submit_hdr_resolve(std::uint16_t view, std::uint16_t texture,
                                            core::ToneMapping curve,
                                            const PreparedQuadGeometry* geometry)
{
    const float resolve_params[4]{tone_mapping_mode(curve), 0.0f, 0.0f, 0.0f};
    bgfx::setUniform(bgfx::UniformHandle{m_hdr_resolve_uniform}, resolve_params);
    bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, bgfx::TextureHandle{texture},
                     bgfx_sampler_flags(MaterialTextureSampler::ClampLinear));
    bgfx::setScissor(UINT16_MAX);
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
    const auto program = bgfx::ProgramHandle{m_hdr_resolve_program};
    if (geometry)
        m_render_host->pass(view).submit_transient(program, geometry->vertices, geometry->indices);
    else
        m_render_host->pass(view).submit(program);
}

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
bool GeometrySubmission::ensure_hdr_intensity()
{
    if (m_editor_hdr_intensity_program == UINT16_MAX && m_assets) {
        const BgfxShaderLoader loader(*m_assets);
        m_editor_hdr_intensity_program =
            loader
                .load_resolved_program("system:/editor-viewport/shaders/bgfx/" +
                                       std::string(loader.shader_variant()) +
                                       "/editor_hdr_intensity")
                .idx;
    }
    return bgfx::isValid(bgfx::ProgramHandle{m_editor_hdr_intensity_program});
}

void GeometrySubmission::submit_hdr_intensity(std::uint16_t view, std::uint16_t texture,
                                              const PreparedQuadGeometry& geometry)
{
    bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, bgfx::TextureHandle{texture},
                     bgfx_sampler_flags(MaterialTextureSampler::ClampNearest));
    bgfx::setScissor(UINT16_MAX);
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
    m_render_host->pass(view).submit_transient(bgfx::ProgramHandle{m_editor_hdr_intensity_program},
                                               geometry.vertices, geometry.indices);
}
#endif

static std::array<float, 8> bloom_uniform(RenderSurfaceExtent source,
                                          const core::StageBloom& bloom) noexcept
{
    const float width = source.width, height = source.height;
    return {1 / width,       1 / height,
            width,           height,
            bloom.threshold, bloom.threshold * bloom.soft_knee,
            bloom.scatter,   0};
}

bool GeometrySubmission::submit_bloom_step(std::uint16_t view, std::uint16_t texture,
                                           RenderSurfaceExtent source, BloomStep step,
                                           const core::StageBloom& bloom)
{
    const bgfx::ProgramHandle program{step == BloomStep::Extract ? m_bloom_extract_program
                                      : step == BloomStep::Down  ? m_bloom_down_program
                                                                 : m_bloom_up_program};
    QuadCommand quad;
    quad.rect = {0, 0, 1, 1};
    quad.uv = RenderHost::surface_uv();
    PreparedQuadGeometry geometry;
    if (!prepare_quad_geometry(quad, geometry))
        return false;
    const auto values = bloom_uniform(source, bloom);
    bgfx::setUniform(bgfx::UniformHandle{m_bloom_uniform}, values.data(), 2);
    bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, bgfx::TextureHandle{texture},
                     bgfx_sampler_flags(step == BloomStep::Extract
                                            ? MaterialTextureSampler::ClampNearest
                                            : MaterialTextureSampler::ClampLinear));
    bgfx::setScissor(UINT16_MAX);
    bgfx::setState(BGFX_STATE_WRITE_RGB |
                   (step == BloomStep::Up
                        ? BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ONE)
                        : BGFX_STATE_WRITE_A));
    m_render_host->pass(view).submit_transient(program, geometry.vertices, geometry.indices);
    return true;
}

void GeometrySubmission::submit_bloom_resolve(std::uint16_t view, std::uint16_t scene,
                                              RenderSurfaceExtent extent,
                                              std::uint16_t bloom_texture, core::ToneMapping curve,
                                              const core::StageBloom& bloom,
                                              StageOutputInspection inspection,
                                              const PreparedQuadGeometry& geometry)
{
    const float resolve_params[4]{tone_mapping_mode(curve), bloom.intensity,
                                  static_cast<float>(inspection), 0.0f};
    const auto values = bloom_uniform(extent, bloom);
    bgfx::setUniform(bgfx::UniformHandle{m_hdr_resolve_uniform}, resolve_params);
    bgfx::setUniform(bgfx::UniformHandle{m_bloom_uniform}, values.data(), 2);
    bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, bgfx::TextureHandle{scene},
                     bgfx_sampler_flags(MaterialTextureSampler::ClampNearest));
    bgfx::setTexture(1, bgfx::UniformHandle{m_bloom_sampler}, bgfx::TextureHandle{bloom_texture},
                     bgfx_sampler_flags(MaterialTextureSampler::ClampLinear));
    bgfx::setScissor(UINT16_MAX);
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
    m_render_host->pass(view).submit_transient(bgfx::ProgramHandle{m_bloom_resolve_program},
                                               geometry.vertices, geometry.indices);
}

bool GeometrySubmission::submit_stage_blur(std::uint16_t view, std::uint16_t texture, Rect uv,
                                           const std::array<float, 12>& values)
{
    const bgfx::ProgramHandle program{m_stage_blur_program};
    QuadCommand quad;
    quad.rect = {0, 0, 1, 1};
    quad.uv = uv;
    PreparedQuadGeometry geometry;
    if (!bgfx::isValid(program) || !prepare_quad_geometry(quad, geometry))
        return false;
    bgfx::setUniform(bgfx::UniformHandle{m_stage_blur_uniform}, values.data(), 3);
    bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, bgfx::TextureHandle{texture},
                     bgfx_sampler_flags(MaterialTextureSampler::ClampLinear));
    bgfx::setScissor(UINT16_MAX);
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
    m_render_host->pass(view).submit_transient(program, geometry.vertices, geometry.indices);
    return true;
}

void GeometrySubmission::reset_direct_canvas()
{
    m_direct_canvas_next_budget = 0;
    m_direct_text_next_budget = 0;
    m_direct_grid_next_budget.clear();
    m_render_host->direct_grids.reset();
    m_render_host->direct_canvas.reset();
    m_render_host->direct_stage_text.reset();
}

core::Result<std::vector<RetainedDirectCanvasBatchLease>, core::Diagnostics>
GeometrySubmission::retain_direct_canvas(std::span<const QuadBatch* const> batches)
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
            if (command.surface_source || (command.grid && !grid_demand(*command.grid)))
                return reject("stage.direct_canvas_geometry_invalid",
                              "Direct Canvas requires artwork quads or valid grids");
            if (command.video_alpha_required && !command.video_alpha_mask)
                return reject("stage.canvas_material_unavailable",
                              "Direct Canvas video alpha binding unavailable");
            RetainedDirectCanvasBatch::Draw draw;
            draw.first = i;
            draw.blend_mode = command.blend_mode;
            if (const auto* reason = reject_quad_effects(command))
                return reject(reason->code, reason->message);
            draw.color_matrix = command.color_matrix;
            draw.emission = command.emission;
            draw.uv = command.uv;
            if (command.visual_mask) {
                if (!command.visual_mask->texture.valid())
                    return reject(visual_mask_missing.code, visual_mask_missing.message);
                draw.visual_mask = pack_visual_mask(canvas_mask(command), command.uv);
                draw.visual_mask_texture = {command.visual_mask->texture.handle};
            }
            if (const auto* reason = reject_deformation(command))
                return reject(reason->code, reason->message);
            if (command.deformation) {
                draw.deformation = pack_deformation(command);
                if (command.deformation->weighted)
                    draw.deformation_weights = {command.deformation->weights.handle};
            }
            draw.clip = command.clip;
            if (command.particles) {
                const auto& particles = *command.particles;
                if (particles.source && particles.source->pool &&
                    particles.source->pool->storage.format) {
                    draw.program = bind_particles(particles, command.color.a, command.blend_mode,
                                                  command.visual_mask, MaterialOutputPipeline::Sdr,
                                                  draw.material.emplace());
                    if (!bgfx::isValid(draw.program) ||
                        !ensure_particle_quads(particles.source->capacity))
                        return reject("stage.canvas_material_unavailable",
                                      "Direct Canvas particle Material binding unavailable");
                }
                packet->draws.push_back(std::move(draw));
                continue;
            }
            if (command.text) {
                if (!m_prepare_text || !command.text->layout)
                    return reject("stage.text_renderer_unavailable",
                                  "Stage Text draw is unavailable");
                draw.text = true;
                packet->draws.push_back(std::move(draw));
                continue;
            }
            if (command.video_alpha_mask) {
                draw.mask = bgfx::TextureHandle{command.video_alpha_mask->handle};
                if (!bgfx::isValid(draw.mask))
                    return reject("stage.canvas_material_unavailable",
                                  "Direct Canvas video alpha binding unavailable");
            }
            if (command.material.valid()) {
                if ((command.color_matrix || command.emission || command.visual_mask) &&
                    !accepts_fragment_effects(command.material, false)) {
                    const auto& reason = command.emission       ? emission_custom_fragment
                                         : command.color_matrix ? color_matrix_custom_fragment
                                                                : visual_mask_custom_fragment;
                    return reject(reason.code, reason.message);
                }
                draw.material.emplace();
                std::uint16_t program = UINT16_MAX;
                if (!bind_material_quad(command, std::nullopt, program, &*draw.material))
                    return reject("stage.canvas_material_unavailable",
                                  "Direct Canvas Material binding unavailable");
                draw.program = bgfx::ProgramHandle{program};
            } else {
                const bool masked = bgfx::isValid(draw.mask);
                draw.program = bgfx::ProgramHandle{
                    effect_quad_program(command, masked ? m_video_alpha_program : m_quad_program)};
                draw.texture = bgfx::TextureHandle{command.texture.valid() ? command.texture.handle
                                                                           : m_white_texture};
                draw.sampler = command.texture.valid() ? command.texture_sampler
                                                       : MaterialTextureSampler::ClampLinear;
                if (!bgfx::isValid(draw.program) || !bgfx::isValid(draw.texture) ||
                    !bgfx::isValid(bgfx::UniformHandle{m_sampler}) ||
                    (masked && !bgfx::isValid(bgfx::UniformHandle{m_video_alpha_sampler})))
                    return reject("stage.canvas_material_unavailable",
                                  "Direct Canvas built-in binding unavailable");
                if (!masked && !command.grid && !command.visual_mask && !command.emission &&
                    !packet->draws.empty()) {
                    auto& last = packet->draws.back();
                    if (!last.text && !last.emission && !commands[last.first].grid &&
                        !commands[last.first].particles && !last.material &&
                        !bgfx::isValid(last.mask) && last.program.idx == draw.program.idx &&
                        last.texture.idx == draw.texture.idx && last.sampler == draw.sampler &&
                        last.blend_mode == draw.blend_mode &&
                        last.color_matrix == draw.color_matrix && last.clip == draw.clip &&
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
GeometrySubmission::prepare_direct_canvas(std::span<const RetainedDirectCanvasBatchLease> batches)
{
    using Result = core::Result<std::vector<DirectCanvasBatchLease>, core::Diagnostics>;
    const auto reject = [](const char* code, const char* message) {
        return Result::failure({{.code = code, .message = message}});
    };
    std::size_t total = 0, text_quads = 0;
    for (const auto& batch : batches) {
        if (!batch || batch->commands.commands().size() > SIZE_MAX - total)
            return reject("stage.transient_capacity", "Invalid retained Canvas batch");
        for (const auto& command : batch->commands.commands()) {
            if (!command.text) {
                ++total;
            } else if (command.text->layout) {
                const auto quads = command.text->layout->full_reveal_quad_budget();
                if (quads > SIZE_MAX - text_quads)
                    return reject("stage.transient_capacity", "Invalid retained Text budget");
                text_quads += quads;
            }
        }
    }
    if (total > m_render_host->direct_canvas.remaining())
        return reject("stage.transient_capacity", "Direct Canvas reserved geometry exhausted");
    if (text_quads > m_render_host->direct_stage_text.remaining())
        return reject("stage.transient_capacity", "Direct Canvas reserved Text geometry exhausted");
    // Neither endpoint has submitted yet. If a later binding or glyph fails,
    // reclaim both cursors so the already-published replay can still render.
    struct PreparationReservation {
        bgfx_backend::DirectCanvasArena& canvas;
        bgfx_backend::DirectCanvasArena& text;
        std::size_t canvas_cursor = canvas.cursor();
        std::size_t text_cursor = text.cursor();
        bgfx_backend::DirectGridArena& grids;
        std::size_t grid_cursor = grids.cursor();
        bool complete = false;
        ~PreparationReservation()
        {
            if (!complete) {
                canvas.rewind(canvas_cursor);
                text.rewind(text_cursor);
                grids.rewind(grid_cursor);
            }
        }
    } reservation{.canvas = m_render_host->direct_canvas,
                  .text = m_render_host->direct_stage_text,
                  .grids = m_render_host->direct_grids};
    std::vector<DirectCanvasBatchLease> result;
    result.reserve(batches.size());
    for (const auto& retained : batches) {
        auto packet = std::make_shared<PreparedDirectCanvasBatch>();
        packet->retained = retained;
        packet->frame = m_render_host->last_submitted_bgfx_frame();
        const auto& commands = retained->commands.commands();
        for (const auto& draw : retained->draws) {
            if (draw.text) {
                auto paint = *commands[draw.first].text;
                paint.opacity *= commands[draw.first].color.a;
                auto prepared = m_prepare_text(paint, true, std::nullopt);
                if (!prepared)
                    return reject("stage.text_submission_failed",
                                  "Stage Text geometry or Material binding unavailable");
                packet->draws.push_back({&draw, {}, std::move(prepared)});
                continue;
            }
            if (commands[draw.first].particles) {
                packet->draws.push_back({.binding = &draw});
                continue;
            }
            if (commands[draw.first].grid) {
                const auto* slice = m_render_host->direct_grids.take(*commands[draw.first].grid);
                if (!slice)
                    return reject("stage.transient_capacity",
                                  "Direct Canvas reserved grid exhausted");
                PreparedQuadGeometry geometry{slice->vertices, slice->indices};
                write_grid_geometry(commands[draw.first], geometry.vertices, geometry.indices);
                packet->draws.push_back({.binding = &draw, .grid = geometry});
                continue;
            }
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
    reservation.complete = true;
    return Result::success(std::move(result));
}

core::Result<void, core::Diagnostics>
GeometrySubmission::admit_direct_canvas(std::span<const QuadBatch* const> batches,
                                        std::size_t quad_budget, const QuadBatch* binding_samples,
                                        std::size_t text_quad_budget,
                                        std::span<const GridSize> grid_budget)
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
    const auto canvas_quads = std::max(quad_budget, count);
    if (!m_render_host->direct_canvas.reserve(canvas_quads, quad_vertex_layout()))
        return Result::failure({{.code = "stage.transient_capacity",
                                 .message = "Direct Canvas geometry reservation unavailable"}});
    std::vector<GridSize> grids;
    for (const auto* batch : batches)
        for (const auto& command : batch->commands())
            if (command.grid)
                grids.push_back(*command.grid);
    cover_grids(grids, grid_budget);
    if (!m_render_host->direct_grids.reserve(grids, quad_vertex_layout()))
        return Result::failure({{.code = "stage.transient_capacity",
                                 .message = "Canvas grid geometry reservation unavailable"}});
    std::size_t text_quads = 0;
    for (const auto* batch : batches)
        for (const auto& command : batch->commands())
            if (command.text && command.text->layout) {
                const auto quads = command.text->layout->full_reveal_quad_budget();
                if (quads > SIZE_MAX - text_quads)
                    return Result::failure({{.code = "stage.transient_capacity",
                                             .message = "Direct Canvas Text budget overflow"}});
                text_quads += quads;
            }
    text_quads = std::max(text_quad_budget, text_quads);
    if (!m_render_host->direct_stage_text.reserve(text_quads, active_text_vertex_layout()))
        return Result::failure(
            {{.code = "stage.transient_capacity",
              .message = "Direct Canvas full-reveal Text reservation unavailable"}});
    // Simulation prewarm may submit silent frames before this picture is drawn. The renewed
    // reservation must cover it, not only the picture before it.
    m_direct_canvas_next_budget = std::max(m_direct_canvas_next_budget, canvas_quads);
    m_direct_text_next_budget = std::max(m_direct_text_next_budget, text_quads);
    cover_grids(m_direct_grid_next_budget, grids);
    return Result::success();
}

core::Result<std::vector<DirectCanvasBatchLease>, core::Diagnostics>
GeometrySubmission::prepare_direct_canvas(std::span<const QuadBatch* const> batches)
{
    auto retained = retain_direct_canvas(batches);
    if (!retained)
        return core::Result<std::vector<DirectCanvasBatchLease>, core::Diagnostics>::failure(
            std::move(retained).error());
    return prepare_direct_canvas(retained.value());
}

DirectCanvasMark GeometrySubmission::mark_direct_canvas() const noexcept
{
    return {.quads = m_render_host->direct_canvas.cursor(),
            .text_quads = m_render_host->direct_stage_text.cursor(),
            .grids = m_render_host->direct_grids.cursor()};
}

void GeometrySubmission::rewind_direct_canvas(const DirectCanvasMark& mark) noexcept
{
    m_render_host->direct_canvas.rewind(mark.quads);
    m_render_host->direct_stage_text.rewind(mark.text_quads);
    m_render_host->direct_grids.rewind(mark.grids);
}

void GeometrySubmission::renew_direct_canvas_reservation()
{
    if (m_direct_canvas_next_budget &&
        !m_render_host->direct_canvas.reserve(m_direct_canvas_next_budget, quad_vertex_layout()))
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Committed direct Canvas reservation lost");
    if (!m_render_host->direct_grids.reserve(m_direct_grid_next_budget, quad_vertex_layout()))
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Committed Canvas grid reservation lost");
    if (m_direct_text_next_budget && !m_render_host->direct_stage_text.reserve(
                                         m_direct_text_next_budget, active_text_vertex_layout()))
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Committed direct Stage Text reservation lost");
}

void GeometrySubmission::submit_direct_canvas(const PreparedDirectCanvasBatch& batch,
                                              std::uint16_t view,
                                              std::optional<RasterScissor> outer,
                                              const QuadClipMap& clip_map)
{
    if (batch.frame != m_render_host->last_submitted_bgfx_frame()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Expired direct Canvas submission");
        return;
    }
    for (const auto& submission : batch.draws) {
        const auto clip = clip_scissor(submission.binding->clip, outer, clip_map);
        if (submission.binding->clip && clip->empty())
            continue;
        if (submission.text) {
            (*submission.text)(view, clip);
            continue;
        }
        const auto& draw = *submission.binding;
        if (const auto& particles = batch.retained->commands.commands()[draw.first].particles) {
            if (draw.material)
                submit_bound_particles(*draw.material, draw.program, particles->source->capacity,
                                       view, clip, stage_blend_state(draw.blend_mode));
            continue;
        }
        const auto& slice = submission.geometry;
        if (submission.grid) {
            RenderPassContext::bind_transient(submission.grid->vertices, submission.grid->indices);
        } else {
            bgfx::setVertexBuffer(0, &slice.vertices, slice.first_quad * 4, slice.quads * 4);
            bgfx::setIndexBuffer(&slice.indices, slice.first_quad * 6, slice.quads * 6);
        }
        if (draw.material)
            draw.material->bind(&m_render_host->simulations);
        else {
            // Uniforms outlive a draw, so an HDR output drawn earlier would leave its value here.
            set_output_pipeline(MaterialOutputPipeline::Sdr, false, draw.blend_mode);
            bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, draw.texture,
                             bgfx_sampler_flags(draw.sampler));
            if (draw.deformation)
                set_deformation(*draw.deformation, draw.deformation_weights);
            const bool effects = draw.color_matrix || draw.visual_mask || draw.emission;
            if (effects) {
                set_emission(draw.emission, draw.uv);
                set_color_grade(draw.color_matrix, false, false);
            }
            if (draw.visual_mask) {
                bgfx::setUniform(bgfx::UniformHandle{m_visual_mask_uniform},
                                 draw.visual_mask->data(), 5);
                bgfx::setTexture(canvas_visual_mask_stage,
                                 bgfx::UniformHandle{m_visual_mask_sampler},
                                 draw.visual_mask_texture,
                                 bgfx_sampler_flags(MaterialTextureSampler::ClampLinear));
            }
            if (bgfx::isValid(draw.mask) || effects)
                bgfx::setTexture(effects ? effect_video_alpha_stage : 1,
                                 bgfx::UniformHandle{m_video_alpha_sampler},
                                 bgfx::isValid(draw.mask) ? draw.mask
                                                          : bgfx::TextureHandle{m_white_texture},
                                 bgfx_sampler_flags(draw.sampler));
        }
        bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                       stage_blend_state(draw.blend_mode));
        set_scissor(clip);
        m_render_host->record_view(view);
        m_render_host->record_merge(submission.grid ? 0 : slice.quads - 1);
        m_render_host->pass(view).submit(draw.program);
    }
}

void GeometrySubmission::initialize(const assets::AssetManager* assets,
                                    assets::AssetLeaseLookupScope scope)
{
    if (!assets) {
        SDL_Log("[renderer] no AssetManager for quad shader");
        return;
    }

    m_assets = assets;
    const BgfxShaderLoader shader_loader(*assets);
    m_quad_program = shader_loader.load_program(SystemShader::Quad).idx;
#if NOVELTEA_ENABLE_MODEL_3D
    m_model_program = shader_loader.load_program(SystemShader::ModelUnlit).idx;
    m_model_pbr_program = shader_loader.load_program(SystemShader::Engine3DPbr).idx;
#if NOVELTEA_ENABLE_MODEL_VRM
    m_model_mtoon_program = shader_loader.load_program(SystemShader::Engine3DMToon).idx;
    m_mtoon_outline_program = shader_loader.load_program(SystemShader::Engine3DMToonOutline).idx;
#endif
    m_model_uniform = bgfx::createUniform("u_ntModel", bgfx::UniformType::Vec4, 3).idx;
#endif
    m_world_mesh_program = shader_loader.load_program(SystemShader::WorldMesh).idx;
    m_engine_3d_unlit_program = shader_loader.load_program(SystemShader::Engine3DUnlit).idx;
    m_shadow_opaque_program = shader_loader.load_program(SystemShader::ShadowOpaque).idx;
    m_shadow_mask_program = shader_loader.load_program(SystemShader::ShadowMask).idx;
    m_shadow_uniforms = {bgfx::createUniform("u_uvTransform", bgfx::UniformType::Vec4).idx,
                         bgfx::createUniform("u_uvRotation", bgfx::UniformType::Vec4).idx,
                         bgfx::createUniform("u_baseColorFactor", bgfx::UniformType::Vec4).idx,
                         bgfx::createUniform("u_alphaParams", bgfx::UniformType::Vec4).idx,
                         bgfx::createUniform("s_baseColor", bgfx::UniformType::Sampler).idx};
    m_world_surface_program = shader_loader.load_program(SystemShader::WorldSurface).idx;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    const std::string editor_base =
        "system:/editor-viewport/shaders/bgfx/" + std::string(shader_loader.shader_variant()) + "/";
    m_editor_mask_program =
        shader_loader.load_resolved_program(editor_base + "editor_outline_mask").idx;
    m_editor_model_mask_program =
        shader_loader.load_resolved_program(editor_base + "editor_model_outline_mask").idx;
    m_editor_outline_program =
        shader_loader.load_resolved_program(editor_base + "editor_outline_composite").idx;
    m_editor_mask_uniform = bgfx::createUniform("u_editorMask", bgfx::UniformType::Vec4).idx;
    m_editor_outline_uniform = bgfx::createUniform("u_editorOutline", bgfx::UniformType::Vec4).idx;
    m_editor_bounds_program =
        shader_loader.load_resolved_program(editor_base + "editor_bounds").idx;
    m_editor_bounds_sampler = bgfx::createUniform("s_editorBounds", bgfx::UniformType::Sampler).idx;
    m_editor_outline_colors =
        bgfx::createUniform("u_editorOutlineColors", bgfx::UniformType::Vec4, 2).idx;
    m_editor_grid_program = shader_loader.load_resolved_program(editor_base + "editor_grid").idx;
    m_editor_grid_rotation =
        bgfx::createUniform("u_editorGridRotation", bgfx::UniformType::Mat4).idx;
    m_editor_grid_camera = bgfx::createUniform("u_editorGridCamera", bgfx::UniformType::Vec4).idx;
    m_editor_grid_lens = bgfx::createUniform("u_editorGridLens", bgfx::UniformType::Vec4).idx;
#endif
    m_video_alpha_program = shader_loader.load_program(SystemShader::VideoAlpha).idx;
    m_premultiplied_quad_program = shader_loader.load_program(SystemShader::PremultipliedQuad).idx;
    m_graded_quad_program = shader_loader.load_program(SystemShader::GradedQuad).idx;
    m_graded_world_mesh_program = shader_loader.load_program(SystemShader::GradedWorldMesh).idx;
    m_masked_quad_program = shader_loader.load_program(SystemShader::MaskedQuad).idx;
    m_simulation_inspection_program =
        shader_loader.load_program(SystemShader::SimulationInspection).idx;
    m_simulation_inspection_uniform =
        bgfx::createUniform("u_simulationInspection", bgfx::UniformType::Vec4).idx;
    m_simulation_inspection_state1_sampler =
        bgfx::createUniform("s_texState1", bgfx::UniformType::Sampler).idx;
    m_stage_blur_program = shader_loader.load_program(SystemShader::StageBlur).idx;
    m_stage_blur_uniform = bgfx::createUniform("u_stageBlur", bgfx::UniformType::Vec4, 3).idx;
    m_output_pipeline_uniform =
        bgfx::createUniform("u_outputPipeline", bgfx::UniformType::Vec4).idx;
    m_masked_world_mesh_program = shader_loader.load_program(SystemShader::MaskedWorldMesh).idx;
    m_emission_uniform = bgfx::createUniform("u_emission", bgfx::UniformType::Vec4, 3).idx;
    m_emission_sampler = bgfx::createUniform("s_emissionMask", bgfx::UniformType::Sampler).idx;
    m_visual_mask_uniform = bgfx::createUniform("u_visualMask", bgfx::UniformType::Vec4, 5).idx;
    m_visual_mask_sampler = bgfx::createUniform("s_visualMask", bgfx::UniformType::Sampler).idx;
    m_deformation_uniform =
        bgfx::createUniform("u_deform", bgfx::UniformType::Vec4, deformation_uniform_count).idx;
    m_deformation_sampler = bgfx::createUniform("s_deformWeights", bgfx::UniformType::Sampler).idx;
    m_deformation_grid_uniform = bgfx::createUniform("u_deformGrid", bgfx::UniformType::Vec4).idx;
    m_color_grade_uniform = bgfx::createUniform("u_colorGrade", bgfx::UniformType::Vec4, 6).idx;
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
    constexpr std::uint8_t neutral_normal[]{128, 128, 255, 255};
    m_neutral_normal_texture =
        bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8,
                              BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
                              bgfx::copy(neutral_normal, sizeof(neutral_normal)))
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

    m_render_host->shader_program_cache = std::make_unique<BgfxShaderProgramCache>(*assets);
    m_render_host->typed_asset_loader = std::make_unique<BgfxTypedAssetLoader>(*assets);
    m_render_host->typed_asset_loader->set_fallback_texture(bgfx::TextureHandle{m_checker_texture});
    m_render_host->typed_asset_loader->set_shader_material_project(m_shader_materials);
    assets->bind_texture_loader(m_render_host->typed_asset_loader.get());
    assets->bind_model_loader(m_render_host->typed_asset_loader.get());
    assets->bind_hotspot_mask_loader(m_render_host->typed_asset_loader.get());
    assets->bind_shader_program_loader(m_render_host->typed_asset_loader.get());
    assets->bind_material_loader(m_render_host->typed_asset_loader.get());
    m_render_host->material_binder = std::make_unique<BgfxMaterialBinder>(
        *assets, *m_render_host->shader_program_cache, bgfx::TextureHandle{m_checker_texture},
        bgfx::TextureHandle{m_white_texture});
    m_render_host->material_binder->set_asset_lookup_scope(scope);
    m_render_host->material_binder->set_simulation_pool(&m_render_host->simulations);
}

void GeometrySubmission::shutdown(const assets::AssetManager* assets)
{
    m_assets = nullptr;
    if (assets) {
        assets->bind_texture_loader(nullptr);
        assets->bind_model_loader(nullptr);
        assets->bind_hotspot_mask_loader(nullptr);
        assets->bind_shader_program_loader(nullptr);
        assets->bind_material_loader(nullptr);
    }
    m_render_host->material_binder.reset();
    m_render_host->typed_asset_loader.reset();
    m_render_host->shader_program_cache.reset();
    if (bgfx::isValid(bgfx::VertexBufferHandle{m_particle_vertices}))
        bgfx::destroy(bgfx::VertexBufferHandle{m_particle_vertices});
    if (bgfx::isValid(bgfx::IndexBufferHandle{m_particle_indices}))
        bgfx::destroy(bgfx::IndexBufferHandle{m_particle_indices});
    m_particle_vertices = m_particle_indices = UINT16_MAX;
    m_particle_quads = 0;
    if (bgfx::isValid(bgfx::TextureHandle{m_checker_texture}))
        bgfx::destroy(bgfx::TextureHandle{m_checker_texture});
    if (bgfx::isValid(bgfx::TextureHandle{m_white_texture}))
        bgfx::destroy(bgfx::TextureHandle{m_white_texture});
    if (bgfx::isValid(bgfx::TextureHandle{m_neutral_normal_texture}))
        bgfx::destroy(bgfx::TextureHandle{m_neutral_normal_texture});
    m_neutral_normal_texture = UINT16_MAX;
    if (bgfx::isValid(bgfx::UniformHandle{m_sampler}))
        bgfx::destroy(bgfx::UniformHandle{m_sampler});
    if (bgfx::isValid(bgfx::UniformHandle{m_video_alpha_sampler}))
        bgfx::destroy(bgfx::UniformHandle{m_video_alpha_sampler});
    if (bgfx::isValid(bgfx::ProgramHandle{m_quad_program}))
        bgfx::destroy(bgfx::ProgramHandle{m_quad_program});
    if (bgfx::isValid(bgfx::ProgramHandle{m_model_program}))
        bgfx::destroy(bgfx::ProgramHandle{m_model_program});
    if (bgfx::isValid(bgfx::ProgramHandle{m_model_pbr_program}))
        bgfx::destroy(bgfx::ProgramHandle{m_model_pbr_program});
    for (auto program : {m_model_mtoon_program, m_mtoon_outline_program})
        if (bgfx::isValid(bgfx::ProgramHandle{program}))
            bgfx::destroy(bgfx::ProgramHandle{program});
    m_model_mtoon_program = m_mtoon_outline_program = UINT16_MAX;
    if (bgfx::isValid(bgfx::UniformHandle{m_model_uniform}))
        bgfx::destroy(bgfx::UniformHandle{m_model_uniform});
    m_model_program = m_model_pbr_program = m_model_uniform = UINT16_MAX;
    if (bgfx::isValid(bgfx::ProgramHandle{m_world_mesh_program}))
        bgfx::destroy(bgfx::ProgramHandle{m_world_mesh_program});
    if (bgfx::isValid(bgfx::ProgramHandle{m_engine_3d_unlit_program}))
        bgfx::destroy(bgfx::ProgramHandle{m_engine_3d_unlit_program});
    m_engine_3d_unlit_program = UINT16_MAX;
    for (auto program : {m_shadow_opaque_program, m_shadow_mask_program})
        if (bgfx::isValid(bgfx::ProgramHandle{program}))
            bgfx::destroy(bgfx::ProgramHandle{program});
    for (auto uniform : m_shadow_uniforms)
        if (bgfx::isValid(bgfx::UniformHandle{uniform}))
            bgfx::destroy(bgfx::UniformHandle{uniform});
    m_shadow_opaque_program = m_shadow_mask_program = UINT16_MAX;
    m_shadow_uniforms.fill(UINT16_MAX);
    m_warned_shadow_vertices.clear();
    if (bgfx::isValid(bgfx::ProgramHandle{m_world_surface_program}))
        bgfx::destroy(bgfx::ProgramHandle{m_world_surface_program});
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    for (auto program :
         {m_editor_mask_program, m_editor_model_mask_program, m_editor_outline_program,
          m_editor_grid_program, m_editor_bounds_program, m_editor_hdr_intensity_program})
        if (bgfx::isValid(bgfx::ProgramHandle{program}))
            bgfx::destroy(bgfx::ProgramHandle{program});
    for (auto uniform : {m_editor_mask_uniform, m_editor_outline_uniform, m_editor_grid_rotation,
                         m_editor_grid_camera, m_editor_grid_lens, m_editor_bounds_sampler,
                         m_editor_outline_colors})
        if (bgfx::isValid(bgfx::UniformHandle{uniform}))
            bgfx::destroy(bgfx::UniformHandle{uniform});
    m_editor_mask_program = m_editor_outline_program = UINT16_MAX;
    m_editor_model_mask_program = UINT16_MAX;
    m_editor_mask_uniform = m_editor_outline_uniform = UINT16_MAX;
    m_editor_bounds_program = m_editor_bounds_sampler = m_editor_outline_colors = UINT16_MAX;
    m_editor_hdr_intensity_program = UINT16_MAX;
    m_editor_grid_program = m_editor_grid_rotation = m_editor_grid_camera = m_editor_grid_lens =
        UINT16_MAX;
#endif
    if (bgfx::isValid(bgfx::ProgramHandle{m_video_alpha_program}))
        bgfx::destroy(bgfx::ProgramHandle{m_video_alpha_program});
    if (bgfx::isValid(bgfx::ProgramHandle{m_premultiplied_quad_program}))
        bgfx::destroy(bgfx::ProgramHandle{m_premultiplied_quad_program});
    for (auto program :
         {m_simulation_inspection_program, m_stage_blur_program, m_hdr_resolve_program,
          m_bloom_extract_program, m_bloom_down_program, m_bloom_up_program,
          m_bloom_resolve_program, m_graded_quad_program, m_graded_world_mesh_program,
          m_masked_quad_program, m_masked_world_mesh_program})
        if (bgfx::isValid(bgfx::ProgramHandle{program}))
            bgfx::destroy(bgfx::ProgramHandle{program});
    for (auto uniform :
         {m_stage_blur_uniform, m_hdr_resolve_uniform, m_bloom_uniform, m_bloom_sampler,
          m_output_pipeline_uniform, m_color_grade_uniform, m_emission_uniform, m_emission_sampler,
          m_visual_mask_uniform, m_visual_mask_sampler, m_deformation_uniform,
          m_deformation_sampler, m_deformation_grid_uniform})
        if (bgfx::isValid(bgfx::UniformHandle{uniform}))
            bgfx::destroy(bgfx::UniformHandle{uniform});
    m_masked_quad_program = m_masked_world_mesh_program = UINT16_MAX;
    if (bgfx::isValid(bgfx::UniformHandle{m_simulation_inspection_uniform}))
        bgfx::destroy(bgfx::UniformHandle{m_simulation_inspection_uniform});
    if (bgfx::isValid(bgfx::UniformHandle{m_simulation_inspection_state1_sampler}))
        bgfx::destroy(bgfx::UniformHandle{m_simulation_inspection_state1_sampler});
    m_simulation_inspection_program = m_simulation_inspection_uniform =
        m_simulation_inspection_state1_sampler = UINT16_MAX;
    m_stage_blur_program = m_stage_blur_uniform = UINT16_MAX;
    m_bloom_extract_program = m_bloom_down_program = m_bloom_up_program = UINT16_MAX;
    m_bloom_resolve_program = m_bloom_uniform = m_bloom_sampler = UINT16_MAX;
    m_hdr_resolve_program = m_hdr_resolve_uniform = m_output_pipeline_uniform = UINT16_MAX;
    m_emission_uniform = m_emission_sampler = UINT16_MAX;
    m_visual_mask_uniform = m_visual_mask_sampler = UINT16_MAX;
    m_deformation_uniform = m_deformation_sampler = m_deformation_grid_uniform = UINT16_MAX;
    m_graded_quad_program = m_graded_world_mesh_program = m_color_grade_uniform = UINT16_MAX;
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

bool GeometrySubmission::ensure_particle_quads(std::uint32_t capacity)
{
    if (capacity <= m_particle_quads)
        return true;
    if (capacity > core::max_particle_count)
        return false;
    const auto quads = std::bit_ceil(std::max<std::uint32_t>(capacity, 1024));
    const auto* vertices = bgfx::alloc(quads * 4 * 3 * sizeof(float));
    const auto* indices = bgfx::alloc(quads * 6 * sizeof(std::uint32_t));
    auto* vertex = reinterpret_cast<float*>(vertices->data);
    auto* index = reinterpret_cast<std::uint32_t*>(indices->data);
    for (std::uint32_t quad = 0; quad < quads; ++quad) {
        for (const auto corner : {Vec2{-.5f, -.5f}, {.5f, -.5f}, {.5f, .5f}, {-.5f, .5f}}) {
            *vertex++ = corner.x;
            *vertex++ = corner.y;
            *vertex++ = static_cast<float>(quad);
        }
        for (const std::uint32_t corner : {0u, 1u, 2u, 0u, 2u, 3u})
            *index++ = quad * 4 + corner;
    }
    bgfx::VertexLayout layout;
    layout.begin().add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float).end();
    const auto vertex_buffer = bgfx::createVertexBuffer(vertices, layout);
    const auto index_buffer = bgfx::createIndexBuffer(indices, BGFX_BUFFER_INDEX32);
    if (!bgfx::isValid(vertex_buffer) || !bgfx::isValid(index_buffer)) {
        if (bgfx::isValid(vertex_buffer))
            bgfx::destroy(vertex_buffer);
        if (bgfx::isValid(index_buffer))
            bgfx::destroy(index_buffer);
        return false;
    }
    if (m_particle_quads) {
        bgfx::destroy(bgfx::VertexBufferHandle{m_particle_vertices});
        bgfx::destroy(bgfx::IndexBufferHandle{m_particle_indices});
    }
    m_particle_vertices = vertex_buffer.idx;
    m_particle_indices = index_buffer.idx;
    m_particle_quads = quads;
    return true;
}

bgfx::ProgramHandle GeometrySubmission::bind_particles(const ParticleDraw& particles, float opacity,
                                                       stage_node_registry::BlendMode blend_mode,
                                                       const std::optional<VisualMaskDraw>& mask,
                                                       MaterialOutputPipeline pipeline,
                                                       PreparedMaterialBindings& prepared)
{
    const auto& source = *particles.source;
    if (!m_shader_materials || !m_render_host->material_binder)
        return BGFX_INVALID_HANDLE;
    const auto& pool = *source.pool;
    ParticleDrawMaterialInputs inputs{.params = {static_cast<float>(pool.desc.extent.width),
                                                 static_cast<float>(pool.desc.extent.height),
                                                 static_cast<float>(source.capacity),
                                                 particle_age_unit(pool.storage, source.fixed_fps)},
                                      .emitter_transform = particles.simulation,
                                      .view = particles.view,
                                      .blend_mode = blend_mode};
    if (mask) {
        if (!mask->texture.valid())
            return BGFX_INVALID_HANDLE;
        inputs.visual_mask = pack_visual_mask(mask, {0, 0, 1, 1}, &particles.node);
        inputs.visual_mask_texture = {mask->texture.handle};
    }
    inputs.visual_mask[19] = 1 - std::clamp(opacity * particles.opacity, 0.f, 1.f);
    for (std::uint8_t i = 0; i < inputs.state.size(); ++i)
        inputs.state[i] = {m_render_host->simulations.texture(pool.surface, i)};
    std::vector<ShaderProgramDiagnostic> diagnostics;
    const auto bound = m_render_host->material_binder->bind_material(
        *m_shader_materials, source.material,
        {.role = ShaderRole::ParticleDraw,
         .output_pipeline = pipeline,
         .occurrence_uniform_overrides = source.uniforms,
         .occurrence_texture_overrides = source.textures,
         .standard_inputs = m_shader_standard_inputs,
         .prepared = &prepared,
         .particle_draw = &inputs},
        &diagnostics);
    for (const auto& diagnostic : diagnostics)
        SDL_Log("[renderer] particle Material diagnostic: %s: %s", diagnostic.context.c_str(),
                diagnostic.message.c_str());
    if (!bound.ok)
        return BGFX_INVALID_HANDLE;
    constexpr std::uint8_t first_state_stage = 1;
    for (auto& sampler : prepared.samplers)
        if (sampler.stage >= first_state_stage &&
            sampler.stage < first_state_stage + inputs.state.size())
            sampler.simulation = SimulationTextureSource{
                source.pool, static_cast<std::uint8_t>(sampler.stage - first_state_stage)};
    return bound.program;
}

void GeometrySubmission::submit_bound_particles(const PreparedMaterialBindings& prepared,
                                                bgfx::ProgramHandle program, std::uint32_t capacity,
                                                std::uint16_t view,
                                                std::optional<RasterScissor> clip,
                                                std::uint64_t state)
{
    prepared.bind(&m_render_host->simulations);
    bgfx::setTransform(core::identity_matrix.data());
    bgfx::setVertexBuffer(0, bgfx::VertexBufferHandle{m_particle_vertices}, 0, capacity * 4);
    bgfx::setIndexBuffer(bgfx::IndexBufferHandle{m_particle_indices}, 0, capacity * 6);
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | state);
    set_scissor(clip);
    m_render_host->record_view(view);
    m_render_host->pass(view).submit(program);
}

bool GeometrySubmission::submit_particles(const ParticleDraw& particles, std::uint16_t view,
                                          float opacity, stage_node_registry::BlendMode blend_mode,
                                          std::optional<VisualMaskDraw> mask,
                                          MaterialOutputPipeline pipeline,
                                          std::optional<RasterScissor> clip,
                                          std::uint64_t depth_state)
{
    // Devices without a renderable float format have no pool to draw.
    if (!particles.source || !particles.source->pool || !particles.source->pool->storage.format)
        return true;
    if (!resolve_visual_mask(mask, view) || !ensure_particle_quads(particles.source->capacity))
        return false;
    PreparedMaterialBindings prepared;
    const auto program = bind_particles(particles, opacity, blend_mode, mask, pipeline, prepared);
    if (!bgfx::isValid(program))
        return false;
    submit_bound_particles(prepared, program, particles.source->capacity, view, clip,
                           depth_state | stage_blend_state(blend_mode, pipeline));
    return true;
}

bool GeometrySubmission::submit_quad(const QuadCommand& command, std::uint16_t view, float opacity,
                                     std::optional<RasterScissor> raster_clip,
                                     bool require_complete, bool explicit_clip,
                                     std::optional<StageTextRasterTarget> target)
{
    if (command.text) {
        auto paint = *command.text;
        paint.opacity *= opacity * command.color.a;
        paint.linear_hdr = m_active_output_pipeline == MaterialOutputPipeline::LinearHdr;
        auto prepared = m_prepare_text ? m_prepare_text(paint, false, target) : std::nullopt;
        if (!prepared)
            return false;
        (*prepared)(view, raster_clip);
        return true;
    }
    if (command.particles)
        return submit_particles(*command.particles, view, opacity * command.color.a,
                                command.blend_mode, command.visual_mask, m_active_output_pipeline,
                                raster_clip, 0);
    if (reject_quad_effects(command))
        return false;
    QuadCommand adjusted = command;
    adjusted.color.a *= opacity;
    if (!resolve_visual_mask(adjusted.visual_mask, view))
        return false;
    if (adjusted.surface_source || adjusted.premultiplied_texture) {
        if (adjusted.surface_source) {
            const auto sampled = m_render_host->sampler_texture(*adjusted.surface_source, view);
            if (!sampled)
                return false;
            adjusted.texture = Texture{sampled.value().idx};
            adjusted.linear_texture = m_render_host->surface_format(*adjusted.surface_source) ==
                                      RenderSurfaceFormat::Rgba16f;
        }
        adjusted.uv = RenderHost::surface_uv(adjusted.uv);
        if (adjusted.material.valid())
            return submit_material_quad(adjusted, view, raster_clip);
        return submit_premultiplied_quad(adjusted, view, true,
                                         explicit_clip ? raster_clip : std::nullopt);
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

bool GeometrySubmission::submit_material_quad(const QuadCommand& command, std::uint16_t view,
                                              std::optional<RasterScissor> raster_clip)
{
    std::uint16_t program = UINT16_MAX;
    if (!bind_material_quad(command, view, program, nullptr) || !set_quad_buffers(command))
        return false;

    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                   stage_blend_state(command.blend_mode, m_active_output_pipeline));

    if (raster_clip) {
        const RasterScissor raster_scissor = *raster_clip;
        bgfx::setScissor(static_cast<std::uint16_t>(raster_scissor.x),
                         static_cast<std::uint16_t>(raster_scissor.y),
                         static_cast<std::uint16_t>(raster_scissor.width),
                         static_cast<std::uint16_t>(raster_scissor.height));
    } else {
        bgfx::setScissor(UINT16_MAX);
    }

    m_render_host->record_view(view);
    m_render_host->pass(view).submit(bgfx::ProgramHandle{program});
    return true;
}

bool GeometrySubmission::bind_material_quad(const QuadCommand& command,
                                            std::optional<std::uint16_t> view,
                                            std::uint16_t& program,
                                            PreparedMaterialBindings* prepared)
{
    if (!m_render_host->material_binder)
        return false;

    std::vector<ShaderProgramDiagnostic> diagnostics;
    auto inputs = m_shader_standard_inputs;
    inputs.paint_dimensions = {command.rect.width, command.rect.height};
    inputs.local_pointer = command.local_pointer;
    inputs.local_pointer_state = command.local_pointer_state;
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
    const bool hotspot_overlay = command.is_hotspot_overlay();
    bgfx::TextureHandle hotspot_image = BGFX_INVALID_HANDLE;
    if (hotspot_overlay && command.texture.valid())
        hotspot_image = bgfx::TextureHandle{command.texture.handle};
    bgfx::TextureHandle hotspot_mask = BGFX_INVALID_HANDLE;
    if (command.hotspot_unit_coverage)
        hotspot_mask = bgfx::TextureHandle{m_white_texture};
    else if (command.hotspot_mask && command.hotspot_mask->valid())
        hotspot_mask = bgfx::TextureHandle{command.hotspot_mask->handle};
    const BgfxMaterialBindInputs bind_inputs{
        .role = hotspot_overlay ? ShaderRole::HotspotOverlay : ShaderRole::Engine2D,
        .output_pipeline = hotspot_overlay ? MaterialOutputPipeline::Sdr : m_active_output_pipeline,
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
            if (!view)
                return false;
            const std::array surfaces{
                RenderSurfaceSamplerBinding{"s_texColor", *command.surface_source}};
            const auto result = m_render_host->pass(*view).bind_material(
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
    if (hotspot_overlay && m_active_output_pipeline == MaterialOutputPipeline::LinearHdr) {
        bound.program.idx = linear_hotspot_program(command, bound.program.idx);
        if (!bgfx::isValid(bound.program))
            return false;
    }
    const bool effects =
        (command.color_matrix || command.emission || command.visual_mask) && !hotspot_overlay;
    if (effects && !accepts_fragment_effects(command.material, false)) {
        const auto& reason = command.emission       ? emission_custom_fragment
                             : command.color_matrix ? color_matrix_custom_fragment
                                                    : visual_mask_custom_fragment;
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[%s] %s", reason.code, reason.message);
        return false;
    }

    if (const auto* reason = hotspot_overlay ? nullptr : reject_deformation(command)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[%s] %s", reason->code, reason->message);
        return false;
    }

    const bool surface = command.surface_source || command.premultiplied_texture;
    if (!hotspot_overlay) {
        const auto mask = command.video_alpha_mask
                              ? bgfx::TextureHandle{command.video_alpha_mask->handle}
                              : bgfx::TextureHandle{m_white_texture};
        if (!bgfx::isValid(mask) || !bgfx::isValid(bgfx::UniformHandle{m_video_alpha_sampler}))
            return false;
        // System engine-2d preset shaders are precompiled and share the
        // built-in fragment program, which already knows the alpha compositor.
        // Source-compiled authored shaders are wrapped after their own main()
        // and bind the same renderer-owned sampler at reserved stage 13.
        bool system_quad = false;
        ShaderProgramResolutionResult resolved;
        if (m_shader_materials && m_render_host->shader_program_cache) {
            resolved = resolve_material_shader_program(
                *m_shader_materials, command.material,
                m_render_host->shader_program_cache->active_variant());
            if (resolved.program)
                system_quad =
                    resolved.program->fragment.path.starts_with("system:/shaders/bgfx/") &&
                    resolved.program->fragment.path.ends_with("/quad.fs.bin");
        }
        if (effects) {
            bound.program = bgfx::ProgramHandle{effect_quad_program(command, UINT16_MAX)};
            if (!bgfx::isValid(bound.program))
                return false;
            set_emission(command.emission, command.uv, prepared);
            const auto values = pack_color_grade(command.color_matrix, false, 1, surface);
            const bgfx::UniformHandle uniform{m_color_grade_uniform};
            if (prepared) {
                auto& binding = prepared->renderer_uniforms.emplace_back(
                    PreparedMaterialBindings::RendererUniform{.handle = uniform, .count = 6});
                std::ranges::copy(values, binding.value.begin());
            } else
                bgfx::setUniform(uniform, values.data(), 6);
            if (command.visual_mask && !prepared) {
                if (!set_visual_mask(canvas_mask(command), command.uv))
                    return false;
            } else if (command.visual_mask) {
                const bgfx::TextureHandle texture{command.visual_mask->texture.handle};
                if (!bgfx::isValid(texture))
                    return false;
                auto& binding = prepared->renderer_uniforms.emplace_back(
                    PreparedMaterialBindings::RendererUniform{
                        .handle = bgfx::UniformHandle{m_visual_mask_uniform}, .count = 5});
                std::ranges::copy(pack_visual_mask(canvas_mask(command), command.uv),
                                  binding.value.begin());
                prepared->samplers.push_back(
                    {canvas_visual_mask_stage, bgfx::UniformHandle{m_visual_mask_sampler}, texture,
                     static_cast<std::uint32_t>(
                         bgfx_sampler_flags(MaterialTextureSampler::ClampLinear))});
            }
        } else if (system_quad && surface) {
            if (!bgfx::isValid(bgfx::ProgramHandle{m_premultiplied_quad_program}))
                return false;
            bound.program = bgfx::ProgramHandle{m_premultiplied_quad_program};
        } else if (system_quad && command.video_alpha_mask) {
            if (!bgfx::isValid(bgfx::ProgramHandle{m_video_alpha_program}))
                return false;
            bound.program = bgfx::ProgramHandle{m_video_alpha_program};
        }
        if (command.deformation) {
            if (!effects)
                bound.program = bgfx::ProgramHandle{
                    system_quad
                        ? effect_quad_program(command,
                                              command.surface_source ? m_premultiplied_quad_program
                                              : command.video_alpha_mask ? m_video_alpha_program
                                                                         : m_quad_program)
                        : deformed_program(*command.deformation, std::move(*resolved.program))};
            if (!bgfx::isValid(bound.program))
                return false;
            const auto values = pack_deformation(command);
            const auto weights = command.deformation->weighted
                                     ? bgfx::TextureHandle{command.deformation->weights.handle}
                                     : bgfx::TextureHandle{bgfx::kInvalidHandle};
            if (!prepared)
                set_deformation(values, weights);
            else {
                auto& binding = prepared->renderer_uniforms.emplace_back(
                    PreparedMaterialBindings::RendererUniform{
                        .handle = bgfx::UniformHandle{m_deformation_uniform},
                        .count = deformation_uniform_count});
                std::ranges::copy(values, binding.value.begin());
                if (bgfx::isValid(weights))
                    prepared->samplers.push_back(
                        {canvas_deform_weights_stage, bgfx::UniformHandle{m_deformation_sampler},
                         weights,
                         static_cast<std::uint32_t>(
                             bgfx_sampler_flags(MaterialTextureSampler::ClampLinear))});
            }
        }
        const auto stage =
            static_cast<std::uint8_t>(system_quad && !effects ? 1 : effect_video_alpha_stage);
        if (const auto* caps = bgfx::getCaps(); !caps || stage >= caps->limits.maxTextureSamplers)
            return false;
        const auto flags =
            static_cast<std::uint32_t>(bgfx_backend::bgfx_sampler_flags(command.texture_sampler));
        if (prepared)
            prepared->samplers.push_back(
                {stage, bgfx::UniformHandle{m_video_alpha_sampler}, mask, flags});
        else
            bgfx::setTexture(stage, bgfx::UniformHandle{m_video_alpha_sampler}, mask, flags);
    }

    program = bound.program.idx;
    return true;
}

bool GeometrySubmission::submit_stage_postprocess_quad(const QuadCommand& command,
                                                       std::uint16_t view,
                                                       bgfx::TextureHandle input)
{
    if (!m_shader_materials || !m_render_host->material_binder)
        return false;
    auto standard = m_shader_standard_inputs;
    standard.paint_dimensions = {command.rect.width, command.rect.height};
    standard.viewport_pixel_dimensions = standard.paint_dimensions;
    PreparedMaterialBindings bindings;
    const auto bound =
        m_render_host->material_binder->bind_material(*m_shader_materials, command.material,
                                                      {.role = ShaderRole::Postprocess,
                                                       .quad_command = &command,
                                                       .standard_inputs = standard,
                                                       .postprocess_source = input,
                                                       .prepared = &bindings},
                                                      nullptr);
    const auto pipeline = bgfx_backend::material_pipeline_state(ShaderRole::Postprocess);
    if (!bound.ok || !bgfx::isValid(bound.program) || !pipeline || !set_quad_buffers(command))
        return false;
    bindings.bind(&m_render_host->simulations);
    bgfx::setState(*pipeline);
    bgfx::setScissor(UINT16_MAX);
    m_render_host->record_view(view);
    m_render_host->pass(view).submit(bound.program);
    return true;
}

bool GeometrySubmission::submit_postprocess_quad(const QuadCommand& command, std::uint16_t view,
                                                 RenderSurface input,
                                                 std::optional<RenderSurface> output)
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
    m_render_host->record_view(view);
    m_render_host->pass(view).submit(bound.program);
    return true;
}

bool GeometrySubmission::submit_transition_quad(const QuadCommand& command, std::uint16_t view,
                                                RenderSurface source, RenderSurface target,
                                                float progress)
{
    if (!m_shader_materials || !m_render_host->material_binder || !set_quad_buffers(command))
        return false;
    auto inputs = m_shader_standard_inputs;
    inputs.transition_progress = progress;
    inputs.paint_dimensions = {command.rect.width, command.rect.height};
    const std::array surfaces = {RenderSurfaceSamplerBinding{"s_source", source},
                                 RenderSurfaceSamplerBinding{"s_target", target}};
    std::vector<ShaderProgramDiagnostic> diagnostics;
    const auto binding = m_render_host->pass(view).bind_material(
        *m_shader_materials, command.material,
        BgfxMaterialBindInputs{.role = ShaderRole::Transition, .standard_inputs = inputs}, surfaces,
        std::nullopt, &diagnostics);
    const auto state = material_pipeline_state(ShaderRole::Transition);
    if (!binding || !binding.value().ok || !bgfx::isValid(binding.value().program) || !state) {
        for (const auto& diagnostic : diagnostics)
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[renderer] %s: %s",
                         diagnostic.context.c_str(), diagnostic.message.c_str());
        bgfx::discard();
        return false;
    }
    bgfx::setState(*state);
    bgfx::setScissor(UINT16_MAX);
    m_render_host->record_view(view);
    m_render_host->pass(view).submit(binding.value().program);
    return true;
}

bool GeometrySubmission::submit_default_quad(const QuadCommand& command, std::uint16_t view,
                                             std::optional<RasterScissor> raster_clip)
{
    (void)command.depth;
    const bool masked = command.video_alpha_mask.has_value();
    if (masked && (!bgfx::isValid(bgfx::ProgramHandle{m_video_alpha_program}) ||
                   !bgfx::isValid(bgfx::UniformHandle{m_video_alpha_sampler}) ||
                   !command.video_alpha_mask->valid() ||
                   !bgfx::isValid(bgfx::TextureHandle{command.video_alpha_mask->handle})))
        return false;
    const auto program = bgfx::ProgramHandle{
        effect_quad_program(command, masked ? m_video_alpha_program : m_quad_program)};
    const bool effects = command.color_matrix || command.emission || command.visual_mask;
    if (!bgfx::isValid(program) || !bgfx::isValid(bgfx::UniformHandle{m_sampler}) ||
        reject_deformation(command))
        return false;
    if (!set_quad_buffers(command))
        return false;
    if (command.deformation)
        set_deformation(pack_deformation(command),
                        bgfx::TextureHandle{command.deformation->weights.handle});

    const uint16_t texture = command.texture.handle;
    const bool use_texture = texture != UINT16_MAX && bgfx::isValid(bgfx::TextureHandle{texture});
    const auto texture_handle =
        use_texture ? bgfx::TextureHandle{texture} : bgfx::TextureHandle{m_white_texture};
    if (!bgfx::isValid(texture_handle))
        return false;
    const auto sampler =
        use_texture ? command.texture_sampler : MaterialTextureSampler::ClampLinear;
    set_output_pipeline(m_active_output_pipeline, command.linear_texture, command.blend_mode);
    bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, texture_handle,
                     bgfx_backend::bgfx_sampler_flags(sampler));
    if (command.visual_mask && !set_visual_mask(canvas_mask(command), command.uv))
        return false;
    if (effects) {
        set_emission(command.emission, command.uv);
        set_color_grade(command.color_matrix, false, false);
    }
    if (masked || effects)
        bgfx::setTexture(
            effects ? effect_video_alpha_stage : 1, bgfx::UniformHandle{m_video_alpha_sampler},
            bgfx::TextureHandle{masked ? command.video_alpha_mask->handle : m_white_texture},
            bgfx_backend::bgfx_sampler_flags(sampler));
    auto state = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                 stage_blend_state(command.blend_mode, m_active_output_pipeline);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    if (command.editor_wireframe)
        state |= BGFX_STATE_PT_LINES;
#endif
    bgfx::setState(state);

    // Per-draw-call scissor from the current stack top.
    if (raster_clip) {
        const RasterScissor raster_scissor = *raster_clip;
        bgfx::setScissor(static_cast<std::uint16_t>(raster_scissor.x),
                         static_cast<std::uint16_t>(raster_scissor.y),
                         static_cast<std::uint16_t>(raster_scissor.width),
                         static_cast<std::uint16_t>(raster_scissor.height));
    } else {
        bgfx::setScissor(UINT16_MAX);
    }

    m_render_host->record_view(view);
    m_render_host->pass(view).submit(program);
    return true;
}

bool GeometrySubmission::submit_premultiplied_quad(const QuadCommand& command, std::uint16_t view,
                                                   bool blend,
                                                   std::optional<RasterScissor> raster_clip)
{
    if (reject_deformation(command) ||
        (!m_render_host->bind_surface_quad(command) && !set_quad_buffers(command)))
        return false;

    const uint16_t texture = command.texture.handle;
    const bool use_texture = texture != UINT16_MAX && bgfx::isValid(bgfx::TextureHandle{texture});
    const auto program =
        bgfx::ProgramHandle{effect_quad_program(command, m_premultiplied_quad_program)};
    if (!use_texture || !bgfx::isValid(program) || !bgfx::isValid(bgfx::UniformHandle{m_sampler}))
        return false;

    set_output_pipeline(m_active_output_pipeline, command.linear_texture, command.blend_mode);
    bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, bgfx::TextureHandle{texture},
                     bgfx_backend::bgfx_sampler_flags(command.texture_sampler));
    if (command.deformation)
        set_deformation(pack_deformation(command),
                        bgfx::TextureHandle{command.deformation->weights.handle});
    if (command.visual_mask && !set_visual_mask(canvas_mask(command), command.uv))
        return false;
    if (command.color_matrix || command.emission || command.visual_mask) {
        set_emission(command.emission, command.uv);
        set_color_grade(command.color_matrix, false, true);
        bgfx::setTexture(effect_video_alpha_stage, bgfx::UniformHandle{m_video_alpha_sampler},
                         bgfx::TextureHandle{m_white_texture});
    }
    uint64_t state = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A;
    if (blend)
        state |= stage_blend_state(command.blend_mode, m_active_output_pipeline);
    bgfx::setState(state);
    if (raster_clip)
        bgfx::setScissor(static_cast<std::uint16_t>(raster_clip->x),
                         static_cast<std::uint16_t>(raster_clip->y),
                         static_cast<std::uint16_t>(raster_clip->width),
                         static_cast<std::uint16_t>(raster_clip->height));
    else
        bgfx::setScissor(UINT16_MAX);
    m_render_host->record_view(view);
    m_render_host->pass(view).submit(program);
    return true;
}

void GeometrySubmission::submit_copy_quad(const QuadCommand& command, std::uint16_t view)
{
    submit_premultiplied_quad(command, view, false);
}

void GeometrySubmission::submit_simulation_inspection(const QuadCommand& command,
                                                      std::uint16_t view, std::uint16_t texture,
                                                      std::uint16_t state1_texture,
                                                      std::uint8_t mode_index, float age_unit)
{
    const bgfx::ProgramHandle program{m_simulation_inspection_program};
    const bgfx::UniformHandle mode{m_simulation_inspection_uniform};
    if (!m_initialized || !bgfx::isValid(program) || !bgfx::isValid(mode) ||
        !bgfx::isValid(bgfx::TextureHandle{texture}) || !set_quad_buffers(command))
        return;
    const float options[] = {static_cast<float>(mode_index),
                             bgfx::getCaps()->originBottomLeft ? 1.f : 0.f, age_unit, 0.f};
    bgfx::setUniform(mode, options);
    constexpr std::uint32_t point_clamp =
        BGFX_SAMPLER_POINT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, bgfx::TextureHandle{texture}, point_clamp);
    if (bgfx::isValid(bgfx::UniformHandle{m_simulation_inspection_state1_sampler})) {
        const bgfx::TextureHandle state1 = bgfx::isValid(bgfx::TextureHandle{state1_texture})
                                               ? bgfx::TextureHandle{state1_texture}
                                               : bgfx::TextureHandle{texture};
        bgfx::setTexture(1, bgfx::UniformHandle{m_simulation_inspection_state1_sampler}, state1,
                         point_clamp);
    }
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
    bgfx::setScissor(UINT16_MAX);
    m_render_host->record_view(view);
    m_render_host->pass(view).submit(program);
}

void GeometrySubmission::submit_fullscreen_color(const QuadCommand& command, std::uint16_t view)
{
    if (!m_initialized || !bgfx::isValid(bgfx::ProgramHandle{m_quad_program})) {
        return;
    }

    if (!set_quad_buffers(command)) {
        return;
    }

    set_output_pipeline(MaterialOutputPipeline::Sdr);
    bgfx::setTexture(0, bgfx::UniformHandle{m_sampler}, bgfx::TextureHandle{m_white_texture},
                     bgfx_backend::bgfx_sampler_flags(MaterialTextureSampler::ClampLinear));
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                   BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));
    bgfx::setScissor(UINT16_MAX);
    m_render_host->record_view(view);
    m_render_host->pass(view).submit(bgfx::ProgramHandle{m_quad_program});
}

} // namespace bgfx_backend
} // namespace noveltea
