#pragma once

#include "noveltea/core/spatial_stage.hpp"

namespace noveltea::editor_preview {

using CanvasOutline = std::array<Vec2, 4>;

// Centered stroke (total width) in projected screen/reference coordinates. The
// returned quads (or degenerate quads for triangles) are clipped to the output.
[[nodiscard]] std::vector<CanvasOutline> canvas_centered_outline(const CanvasOutline& outline,
                                                                 float width, Rect clip);

enum class BoundsCorner {
    NorthWest,
    NorthEast,
    SouthWest,
    SouthEast,
    North,
    East,
    South,
    West
};

struct CanvasModifiers {
    bool shift = false;
    bool alt = false;
    bool ctrl_or_cmd = false;
};

struct CanvasHandle {
    BoundsCorner corner;
    Vec2 point;
    const char* cursor;
};

[[nodiscard]] std::array<CanvasHandle, 8> canvas_resize_handles(const CanvasOutline& outline);
[[nodiscard]] std::optional<CanvasHandle> hit_canvas_resize(const CanvasOutline& outline,
                                                            Vec2 point, float radius = 8);
[[nodiscard]] std::array<Vec2, 4> canvas_rotation_handles(const CanvasOutline& outline,
                                                          float offset = 18);
[[nodiscard]] bool hit_canvas_rotation(const CanvasOutline& outline, Vec2 point, float radius = 8,
                                       float offset = 18);
// Text owns its logical bounds independently of generic node bounds.
[[nodiscard]] std::optional<Rect> editable_canvas_bounds(const core::MountedStageNode& node);
[[nodiscard]] std::optional<core::Mat4>
canvas_resize_basis(const core::CanvasStageOutputFrame& output, const core::MountedStageNode& node);

[[nodiscard]] std::optional<Rect> resize_canvas_rect(Rect original, BoundsCorner corner,
                                                     Vec2 local_delta, bool normalized = false,
                                                     CanvasModifiers modifiers = {});
[[nodiscard]] std::optional<core::TransformOverride>
canvas_pivot_sample(const core::Transform& original, Vec3 parent_delta);

} // namespace noveltea::editor_preview
