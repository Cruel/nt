#pragma once
#ifndef NOVELTEA_CORE_STAGE_OUTPUT_VIEW_HPP
#define NOVELTEA_CORE_STAGE_OUTPUT_VIEW_HPP

#include "noveltea/core/result.hpp"
#include "noveltea/core/spatial_math.hpp"

#include <cstdint>
#include <optional>

namespace noveltea::core {

enum class StageOutputFailure : std::uint8_t {
    Missing,
    Hidden,
    Unavailable, // Nothing displays the output, or its Camera has no valid view.
    SurfacePick,
    PointOutside,
    PerspectiveSingularity,
    InvalidPoint,
    InvalidParallax,
    RequiresWorld,
    RequiresCanvas
};
[[nodiscard]] const char* stage_output_failure_code(StageOutputFailure failure) noexcept;

// What one Stage output shows. The viewport is in fitted game reference pixels, or in the local
// pixels of a Render Surface.
struct StageOutputView {
    Rect viewport;
    bool surface = false;
    CameraProjection projection;
    Mat4 camera_world;
};

// The Canvas depth a point lies on, as in CanvasPlacement.
struct CanvasDepth {
    float zpos = 0;
    bool zzoom = true;
};

struct ProjectedStagePoint {
    // Unclamped, and absent behind a World Camera.
    std::optional<Vec2> position = std::nullopt;
    std::optional<Vec2> uv = std::nullopt;
    std::optional<double> depth = std::nullopt; // World only. Signed distance along the view.
    bool in_front = true;
    bool inside = false; // Of the viewport and, in World, the clip range.
};

[[nodiscard]] Vec2 output_position(Rect viewport, Vec2 uv) noexcept;

// Depth applies to Canvas only.
[[nodiscard]] Result<ProjectedStagePoint, StageOutputFailure>
project_stage_point(const StageOutputView& view, Vec3 point, CanvasDepth depth = {});
// Both inverses accept only points inside the viewport, as picking does.
[[nodiscard]] Result<SpatialRay, StageOutputFailure> stage_output_ray(const StageOutputView& view,
                                                                      Vec2 position);
[[nodiscard]] Result<Vec2, StageOutputFailure>
stage_output_canvas_point(const StageOutputView& view, Vec2 position, CanvasDepth depth = {});

} // namespace noveltea::core

#endif // NOVELTEA_CORE_STAGE_OUTPUT_VIEW_HPP
