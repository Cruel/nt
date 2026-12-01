#pragma once

#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/render/quad_batch.hpp"

namespace noveltea {

struct WorldMeshCommand {
    core::WorldPrimitive shape;
    core::Mat4 world = core::identity_matrix;
    Rect uv{0, 0, 1, 1};
    Color color{};
    Texture texture{};
    MaterialTextureSampler texture_sampler = MaterialTextureSampler::ClampLinear;
    bool transparent = false;
    std::optional<RenderSurface> surface_source;
};

// Commands arrive in the evaluated Stage's draw order, not device sort order.
struct WorldMeshBatch {
    core::CameraMatrices camera;
    std::vector<WorldMeshCommand> commands;
};

struct StageSurfacePass {
    RenderSurfaceLease target;
    Rect viewport;
    std::variant<QuadBatch, WorldMeshBatch> content;
};

} // namespace noveltea
