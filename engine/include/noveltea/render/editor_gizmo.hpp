#pragma once

#include "noveltea/core/spatial_math.hpp"

#include <cstdint>
#include <vector>

namespace noveltea {

// CPU-owned indexed geometry in world coordinates. The editor constructs it;
// the renderer only submits it, without owning selection or input state.
struct EditorGizmoVertex {
    Vec3 position;
    Vec3 normal;
    Color color;
};
struct EditorGizmoMesh {
    std::vector<EditorGizmoVertex> vertices;
    std::vector<std::uint16_t> indices;
    bool foremost = false;
};
struct EditorGizmoDraw {
    Rect viewport;
    core::CameraMatrices camera;
    std::vector<EditorGizmoMesh> meshes;
    // Non-overlapping visible reference-space rectangles after later opaque
    // World outputs have covered this viewport.
    std::vector<Rect> clips;
};

} // namespace noveltea
