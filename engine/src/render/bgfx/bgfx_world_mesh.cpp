#include "bgfx_world_mesh.hpp"

#include "render_host.hpp"
#include "bgfx_material_binder.hpp"

#include <cmath>

namespace noveltea::bgfx_backend {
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

} // namespace

bool submit_indexed_world_mesh(RenderHost& host, bgfx::ViewId view, const WorldMeshCommand& command,
                               std::uint16_t mesh_program, std::uint16_t surface_program,
                               std::uint16_t white_texture, std::uint16_t sampler
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
                               ,
                               std::optional<std::uint64_t> editor_state
#endif
)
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
        if (command.hotspot_overlay && command.hotspot_overlay->overlay_triangle) {
            const auto& triangle = *command.hotspot_overlay->overlay_triangle;
            for (std::size_t i = 0; i < 3; ++i) {
                const auto p = triangle[i];
                const auto c = command.color;
                vertices[i] = {std::lerp(x, r, p.x),
                               std::lerp(t, y, p.y),
                               0,
                               uv.x + uv.width * p.x,
                               uv.y + uv.height * p.y,
                               c.r,
                               c.g,
                               c.b,
                               c.a};
            }
            vertices[3] = vertices[2];
            for (auto index : {0, 1, 2, 0, 2, 3})
                *indices++ = static_cast<std::uint16_t>(index);
        } else {
            write_face({{{x, t, 0}, {r, t, 0}, {r, y, 0}, {x, y, 0}}});
        }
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
    if (!command.hotspot_overlay)
        bgfx::setTexture(0, bgfx::UniformHandle{sampler}, texture,
                         bgfx_sampler_flags(command.texture_sampler));
    auto state = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_DEPTH_TEST_LEQUAL;
    if (command.transparent)
        state |= BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
    else
        state |= BGFX_STATE_WRITE_Z;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    if (editor_state)
        state = *editor_state;
#endif
    bgfx::setState(state);
    bgfx::setScissor(UINT16_MAX);
    host.pass(view).submit_transient(program, tvb, tib);
    return true;
}

bool world_transient_capacity(std::uint64_t vertices, std::uint64_t indices)
{
    return vertices <= UINT32_MAX && indices <= UINT32_MAX &&
           bgfx::getAvailTransientVertexBuffer(static_cast<std::uint32_t>(vertices),
                                               mesh_vertex_layout()) >= vertices &&
           bgfx::getAvailTransientIndexBuffer(static_cast<std::uint32_t>(indices)) >= indices;
}
} // namespace noveltea::bgfx_backend
