#include "bgfx_world_mesh.hpp"

#include "render_host.hpp"
#include "bgfx_material_binder.hpp"

#include <cmath>
#include <algorithm>

namespace noveltea::bgfx_backend {
namespace {
struct MeshVertex {
    float x, y, z, nx, ny, nz, tx, ty, tz, tw, u, v, r, g, b, a;
    std::array<std::uint8_t, 4> joints{};
    std::array<float, 4> weights{1, 0, 0, 0};
};
static_assert(sizeof(MeshVertex) == sizeof(core::PreparedModelVertex));
} // namespace

bgfx::VertexLayout engine_3d_vertex_layout()
{
    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Normal, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Tangent, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Float)
        // WebGL2 binds unnormalized integral attributes with
        // glVertexAttribIPointer, which cannot feed a vec4 shader input.
        // Keep the compact byte stream; decode the normalized value in the
        // shared skin helper on every backend.
        .add(bgfx::Attrib::Indices, 4, bgfx::AttribType::Uint8, true)
        .add(bgfx::Attrib::Weight, 4, bgfx::AttribType::Float)
        .end();
    return layout;
}

std::optional<std::vector<core::PreparedModelVertex>>
morph_model_vertices(const core::PreparedModelPrimitive& primitive,
                     const std::map<std::uint32_t, float>& weights,
                     const std::map<std::uint32_t, float>& masked_weights, float mouth_override)
{
    if (!(mouth_override >= 0 && mouth_override <= 1) ||
        (!primitive.mouth_mask.empty() && primitive.mouth_mask.size() != primitive.vertices.size()))
        return std::nullopt;
    auto vertices = primitive.vertices;
    std::vector<bool> changed_frame(vertices.size());
    const auto apply = [&](std::uint32_t target, float target_weight, bool masked) {
        if (!std::isfinite(target_weight) || target >= primitive.morph_deltas.size())
            return false;
        if (target_weight == 0)
            return true;
        for (const auto& delta : primitive.morph_deltas[target]) {
            if (delta.vertex >= vertices.size())
                return false;
            const auto weight =
                masked ? target_weight *
                             (1 - mouth_override * primitive.mouth_mask[delta.vertex] / 255.0f)
                       : target_weight;
            if (weight == 0)
                continue;
            auto& vertex = vertices[delta.vertex];
            for (std::size_t axis = 0; axis < 3; ++axis) {
                vertex.position[axis] += weight * delta.position[axis];
                if (delta.normal)
                    vertex.normal[axis] += weight * (*delta.normal)[axis];
                if (delta.tangent)
                    vertex.tangent[axis] += weight * (*delta.tangent)[axis];
            }
            if (delta.normal || delta.tangent)
                changed_frame[delta.vertex] = true;
        }
        return true;
    };
    const bool attenuate = mouth_override > 0 && !primitive.mouth_mask.empty();
    for (const auto& [target, weight] : masked_weights)
        if (!apply(target, weight, attenuate))
            return std::nullopt;
    for (const auto& [target, weight] : weights)
        if (!apply(target, weight, false))
            return std::nullopt;
    using Direction = std::array<float, 3>;
    const auto dot = [](const Direction& a, const Direction& b) {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    };
    const auto normalize = [&](Direction& value) {
        const auto length = dot(value, value);
        if (!std::isfinite(length) || length <= 1e-12f)
            return false;
        for (auto& axis : value)
            axis /= std::sqrt(length);
        return true;
    };
    const auto finite = [](const auto& value) {
        return std::ranges::all_of(value, [](float v) { return std::isfinite(v); });
    };
    for (std::size_t index = 0; index < vertices.size(); ++index) {
        auto& vertex = vertices[index];
        if (!finite(vertex.position) || !finite(vertex.normal) || !finite(vertex.tangent))
            return std::nullopt;
        if (!changed_frame[index])
            continue;
        if (!normalize(vertex.normal)) {
            vertex.normal = primitive.vertices[index].normal;
            if (!normalize(vertex.normal))
                vertex.normal = {0, 0, 1};
        }
        Direction tangent{vertex.tangent[0], vertex.tangent[1], vertex.tangent[2]};
        const auto orthogonalize = [&] {
            const auto projection = dot(vertex.normal, tangent);
            for (std::size_t axis = 0; axis < 3; ++axis)
                tangent[axis] -= projection * vertex.normal[axis];
            return normalize(tangent);
        };
        if (!orthogonalize()) {
            tangent = std::abs(vertex.normal[0]) < 0.9f ? Direction{1, 0, 0} : Direction{0, 1, 0};
            if (!orthogonalize())
                return std::nullopt;
        }
        std::ranges::copy(tangent, vertex.tangent.begin());
    }
    return vertices;
}

static std::optional<GridSize> planar_grid(const WorldMeshCommand& command)
{
    // An overlay triangle clips the plane itself and is always one triangle.
    if (command.model || command.text || command.particles ||
        !std::holds_alternative<Rect>(command.shape) ||
        (command.hotspot_overlay && command.hotspot_overlay->overlay_triangle))
        return std::nullopt;
    return command.grid;
}

std::optional<GeometryDemand> world_mesh_demand(const WorldMeshCommand& command)
{
    if (std::holds_alternative<core::InputBox>(command.shape))
        return GeometryDemand{24, 36};
    if (const auto grid = planar_grid(command))
        return grid_demand(*grid);
    return GeometryDemand{4, 6};
}

bool submit_indexed_world_mesh(RenderHost& host, bgfx::ViewId view, const WorldMeshCommand& command,
                               std::uint16_t mesh_program, std::uint16_t surface_program,
                               std::uint16_t white_texture, std::uint16_t sampler,
                               MaterialOutputPipeline output,
                               std::optional<std::uint64_t> pipeline_state, bool material_prebound)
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

    auto demand = world_mesh_demand(command);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    const bool wireframe = (pipeline_state.value_or(0) & BGFX_STATE_PT_MASK) == BGFX_STATE_PT_LINES;
    if (wireframe && demand && planar_grid(command))
        demand->indices = grid_line_index_count(*command.grid);
#endif
    bgfx::TransientVertexBuffer tvb;
    bgfx::TransientIndexBuffer tib;
    if (!demand || !RenderPassContext::allocate_transient(
                       engine_3d_vertex_layout(), demand->vertices, demand->indices, tvb, tib))
        return false;
    auto* vertices = reinterpret_cast<MeshVertex*>(tvb.data);
    auto* indices = reinterpret_cast<std::uint16_t*>(tib.data);
    std::uint16_t face = 0;
    // An Engine3D fragment applies output opacity itself, after the Color Matrix.
    auto color = command.color;
    if (material_prebound && command.color_matrix && command.transparent)
        color.a = 1;
    const auto write_face = [&](std::array<Vec3, 4> corners, Vec3 normal, Vec3 tangent) {
        const auto base = static_cast<std::uint16_t>(face * 4);
        const std::array<Vec2, 4> uvs{{{uv.x, uv.y},
                                       {uv.x + uv.width, uv.y},
                                       {uv.x + uv.width, uv.y + uv.height},
                                       {uv.x, uv.y + uv.height}}};
        for (std::size_t i = 0; i < corners.size(); ++i) {
            const auto p = corners[i];
            const auto t = uvs[i];
            const auto c = color;
            vertices[base + i] = {p.x,       p.y,       p.z,       normal.x, normal.y, normal.z,
                                  tangent.x, tangent.y, tangent.z, -1.f,     t.x,      t.y,
                                  c.r,       c.g,       c.b,       c.a};
        }
        // Top-left UVs enumerate the corners clockwise when viewed from the
        // outward normal. Engine3D uses glTF's counterclockwise front faces.
        for (const auto index : {0, 2, 1, 0, 3, 2})
            *indices++ = static_cast<std::uint16_t>(base + index);
        ++face;
    };
    if (const auto* rect = std::get_if<Rect>(&command.shape)) {
        const auto x = rect->x, y = rect->y, r = x + rect->width, t = y + rect->height;
        if (command.hotspot_overlay && command.hotspot_overlay->overlay_triangle) {
            const auto& triangle = *command.hotspot_overlay->overlay_triangle;
            for (std::size_t i = 0; i < 3; ++i) {
                const auto p = triangle[i];
                const auto c = color;
                vertices[i] = {
                    std::lerp(x, r, p.x),  std::lerp(t, y, p.y),   0,   0,   0,   1,  1, 0, 0, -1,
                    uv.x + uv.width * p.x, uv.y + uv.height * p.y, c.r, c.g, c.b, c.a};
            }
            vertices[3] = vertices[2];
            for (auto index : {0, 1, 2, 0, 2, 3})
                *indices++ = static_cast<std::uint16_t>(index);
        } else if (const auto grid = planar_grid(command)) {
            const auto c = color;
            write_grid_vertices(*grid, [&](std::size_t i, float u, float v) {
                vertices[i] = {
                    std::lerp(x, r, u),  std::lerp(t, y, v),   0,   0,   0,   1,  1, 0, 0, -1,
                    uv.x + uv.width * u, uv.y + uv.height * v, c.r, c.g, c.b, c.a};
            });
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
            if (wireframe)
                write_grid_lines(*grid, indices);
            else
#endif
                write_grid_indices(*grid, {0, 2, 1, 0, 3, 2}, indices);
        } else {
            write_face({{{x, t, 0}, {r, t, 0}, {r, y, 0}, {x, y, 0}}}, {0, 0, 1}, {1, 0, 0});
        }
    } else {
        const auto& bounds = std::get<core::InputBox>(command.shape);
        const auto a = bounds.minimum, b = bounds.maximum;
        write_face({{{a.x, b.y, b.z}, {b.x, b.y, b.z}, {b.x, a.y, b.z}, {a.x, a.y, b.z}}},
                   {0, 0, 1}, {1, 0, 0});
        write_face({{{b.x, b.y, a.z}, {a.x, b.y, a.z}, {a.x, a.y, a.z}, {b.x, a.y, a.z}}},
                   {0, 0, -1}, {-1, 0, 0});
        write_face({{{a.x, b.y, a.z}, {a.x, b.y, b.z}, {a.x, a.y, b.z}, {a.x, a.y, a.z}}},
                   {-1, 0, 0}, {0, 0, 1});
        write_face({{{b.x, b.y, b.z}, {b.x, b.y, a.z}, {b.x, a.y, a.z}, {b.x, a.y, b.z}}},
                   {1, 0, 0}, {0, 0, -1});
        write_face({{{a.x, b.y, a.z}, {b.x, b.y, a.z}, {b.x, b.y, b.z}, {a.x, b.y, b.z}}},
                   {0, 1, 0}, {1, 0, 0});
        write_face({{{a.x, a.y, b.z}, {b.x, a.y, b.z}, {b.x, a.y, a.z}, {a.x, a.y, a.z}}},
                   {0, -1, 0}, {1, 0, 0});
    }
    bgfx::setTransform(command.world.data());
    if (!command.hotspot_overlay && !material_prebound)
        bgfx::setTexture(0, bgfx::UniformHandle{sampler}, texture,
                         bgfx_sampler_flags(command.texture_sampler));
    auto state = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_DEPTH_TEST_LEQUAL;
    if (command.transparent)
        state |= stage_blend_state(command.blend_mode, output);
    else
        state |= BGFX_STATE_WRITE_Z;
    if (pipeline_state)
        state = *pipeline_state;
    bgfx::setState(state | BGFX_STATE_MSAA);
    bgfx::setScissor(UINT16_MAX);
    host.pass(view).submit_transient(program, tvb, tib);
    return true;
}

bool world_transient_capacity(std::uint64_t vertices, std::uint64_t indices)
{
    return vertices <= UINT32_MAX && indices <= UINT32_MAX &&
           bgfx::getAvailTransientVertexBuffer(static_cast<std::uint32_t>(vertices),
                                               engine_3d_vertex_layout()) >= vertices &&
           bgfx::getAvailTransientIndexBuffer(static_cast<std::uint32_t>(indices)) >= indices;
}
} // namespace noveltea::bgfx_backend
