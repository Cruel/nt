#pragma once

#include "bgfx_material_binder.hpp"
#include "noveltea/render/stage_surface_pass.hpp"
#include <bgfx/bgfx.h>

namespace noveltea::bgfx_backend {

class RenderHost;

// Shared by immutable Models, dynamic morphs and transient primitive Meshes.
[[nodiscard]] bgfx::VertexLayout engine_3d_vertex_layout();
// masked_weights are scaled by 1 - mouth_override * mouth_mask / 255 at each vertex.
[[nodiscard]] std::optional<std::vector<core::PreparedModelVertex>> morph_model_vertices(
    const core::PreparedModelPrimitive&, const std::map<std::uint32_t, float>& weights,
    const std::map<std::uint32_t, float>& masked_weights = {}, float mouth_override = 0);

// Shared by admission and submission. Invalid grids have no demand.
[[nodiscard]] std::optional<GeometryDemand> world_mesh_demand(const WorldMeshCommand&);

// Indexed World geometry owns its vertex format, index generation and depth/blend state.
bool submit_indexed_world_mesh(RenderHost&, bgfx::ViewId, const WorldMeshCommand&,
                               std::uint16_t mesh_program, std::uint16_t surface_program,
                               std::uint16_t white_texture, std::uint16_t sampler,
                               MaterialOutputPipeline output,
                               std::optional<std::uint64_t> pipeline_state = std::nullopt,
                               bool material_prebound = false);
// The World vertex format is the larger stride used by the Stage admission estimate.
bool world_transient_capacity(std::uint64_t vertices, std::uint64_t indices);

} // namespace noveltea::bgfx_backend
