#pragma once
#ifndef NOVELTEA_RENDER_EDITOR_GIZMO_HPP
#define NOVELTEA_RENDER_EDITOR_GIZMO_HPP

#include "noveltea/core/spatial_math.hpp"
#include "noveltea/render/render_surface.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace noveltea {

enum class EditorSelectionStyle {
    Silhouette,
    Bounds,
    Both
};

struct WorldGizmoStyle {
    float radius = 80.f; // Logical pixels.
    float thickness = 1.5f;
    float opacity = 1.f;
    float pick_tolerance = .10f; // Fraction of the effective radius.
};

struct WorldSelectionStyle {
    EditorSelectionStyle mode = EditorSelectionStyle::Both;
    float outline_width = 2.f; // Logical pixels.
    Color editable{1.f, 157.f / 255, 50.f / 255, 1.f};
    Color read_only{179.f / 255, 138.f / 255, 1.f, 1.f};
    bool occluded_bounds = true;
};

struct WorldViewportStyle {
    WorldGizmoStyle gizmo;
    WorldSelectionStyle selection;
};

struct EditorWorldBoundsEdge {
    Vec3 a;
    Vec3 b;
    bool read_only = false;
};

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
    // Non-overlapping visible reference-space rectangles.
    std::vector<Rect> clips;
    // When set, a later non-surface output overlaps this World output; render
    // the gizmo into a transparent surface and composite it right after this
    // output so later opaque pixels occlude it while transparent space and
    // alpha cutouts leave it visible.
    std::optional<RenderSurface> overlapped_world_surface = std::nullopt;
};

} // namespace noveltea

#endif // NOVELTEA_RENDER_EDITOR_GIZMO_HPP
