#pragma once

#include "noveltea/render/stage_surface_pass.hpp"
#include <bgfx/bgfx.h>

namespace noveltea::bgfx_backend {

class RenderHost;

// Indexed World geometry owns its vertex format, index generation and depth/blend state.
bool submit_indexed_world_mesh(RenderHost&, bgfx::ViewId, const WorldMeshCommand&,
                               std::uint16_t mesh_program, std::uint16_t surface_program,
                               std::uint16_t white_texture, std::uint16_t sampler
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
                               ,
                               std::optional<std::uint64_t> editor_state = std::nullopt
#endif
);
// The World vertex format is the larger stride used by the Stage admission estimate.
bool world_transient_capacity(std::uint64_t vertices, std::uint64_t indices);

} // namespace noveltea::bgfx_backend
