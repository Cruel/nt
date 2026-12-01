#pragma once

#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/render/quad_batch.hpp"

namespace noveltea {

// One producer reservation per possible pooled surface. Layout contexts are
// assigned stable slots during Layout candidate admission, not at draw time.
inline constexpr std::uint16_t layout_surface_producer_capacity = 24;
inline constexpr std::uint16_t layout_surface_views_per_producer = 20;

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

// Typed producer identity. The document host realizes this occurrence in an
// isolated Layout context; meshes only see the generation-checked surface.
struct LayoutSurfaceBatch {
    core::PresentationSnapshotRevision revision;
    core::StageOccurrenceId node;
    core::LayoutId layout;
};

// Authored engine-2d Materials operate in panel UV space. The resolved
// premultiplied result is then projected by the ordinary indexed World path.
struct LayoutSurfaceMaterialBatch {
    QuadBatch batch;
};

struct StageSurfacePass {
    RenderSurfaceLease target;
    Rect viewport;
    std::variant<QuadBatch, WorldMeshBatch, LayoutSurfaceBatch, LayoutSurfaceMaterialBatch> content;
};

} // namespace noveltea
