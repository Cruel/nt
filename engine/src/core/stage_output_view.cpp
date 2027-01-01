#include "noveltea/core/stage_output_view.hpp"

#include <cmath>
#include <numbers>

namespace noveltea::core {
namespace {

bool finite(Vec2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }

Vec2 relative(Rect viewport, Vec2 position)
{
    return {(position.x - viewport.x) / viewport.width,
            (position.y - viewport.y) / viewport.height};
}

} // namespace

const char* stage_output_failure_code(StageOutputFailure failure) noexcept
{
    switch (failure) {
    case StageOutputFailure::Missing:
        return "spatial.output_missing";
    case StageOutputFailure::Hidden:
        return "spatial.output_hidden";
    case StageOutputFailure::Unavailable:
        return "spatial.output_unavailable";
    case StageOutputFailure::SurfacePick:
        return "spatial.surface_pick_unsupported";
    case StageOutputFailure::PointOutside:
        return "spatial.point_outside_output";
    case StageOutputFailure::PerspectiveSingularity:
        return "spatial.perspective_singularity";
    case StageOutputFailure::InvalidPoint:
        return "spatial.invalid_point";
    case StageOutputFailure::InvalidParallax:
        return "spatial.invalid_parallax";
    case StageOutputFailure::RequiresWorld:
        return "spatial.requires_world_stage";
    case StageOutputFailure::RequiresCanvas:
        return "spatial.requires_canvas_stage";
    }
    return "spatial.output_unavailable";
}

Vec2 output_position(Rect viewport, Vec2 uv) noexcept
{
    return {viewport.x + uv.x * viewport.width, viewport.y + uv.y * viewport.height};
}

Result<ProjectedStagePoint, StageOutputFailure> project_stage_point(const StageOutputView& view,
                                                                    Vec3 point, CanvasDepth depth)
{
    using Result = core::Result<ProjectedStagePoint, StageOutputFailure>;
    ProjectedStagePoint result;
    if (const auto* canvas = std::get_if<Canvas2D>(&view.projection)) {
        if (!canvas_view_matrix(*canvas, view.camera_world, view.viewport, 0, true))
            return Result::failure(StageOutputFailure::Unavailable);
        const auto matrix =
            canvas_view_matrix(*canvas, view.camera_world, view.viewport, depth.zpos, depth.zzoom);
        if (!matrix)
            return Result::failure(StageOutputFailure::InvalidParallax);
        const auto projected = transform_point(*matrix, {point.x, point.y, 0});
        result.position = Vec2{projected.x, projected.y};
        result.inside = view.viewport.contains(*result.position);
    } else {
        const auto matrices = camera_matrices(view.projection, view.camera_world, view.viewport);
        if (!matrices)
            return Result::failure(StageOutputFailure::Unavailable);
        // Measure from the eye in doubles, so a large world offset keeps the sign of small depths.
        const auto& eye = view.camera_world;
        const double offset[]{double{point.x} - eye[12], double{point.y} - eye[13],
                              double{point.z} - eye[14]};
        const auto along = [&](std::size_t axis) {
            return offset[0] * matrices->view[axis] + offset[1] * matrices->view[axis + 4] +
                   offset[2] * matrices->view[axis + 8];
        };
        const double forward = -along(2);
        const double distance = std::hypot(offset[0], offset[1], offset[2]);
        if (!std::isfinite(distance))
            return Result::failure(StageOutputFailure::InvalidPoint);
        double half_height = 0;
        double near_clip = 0, far_clip = 0;
        if (const auto* lens = std::get_if<Perspective3D>(&view.projection)) {
            // A point this close to the eye plane has no usable direction at float precision.
            if (std::abs(forward) <= 1e-6 * distance)
                return Result::failure(StageOutputFailure::PerspectiveSingularity);
            half_height = forward * std::tan(lens->vertical_fov_degrees * std::numbers::pi / 360.0);
            near_clip = lens->near_clip;
            far_clip = lens->far_clip;
        } else {
            const auto& orthographic = std::get<Orthographic3D>(view.projection);
            half_height = orthographic.vertical_size / 2.0;
            near_clip = orthographic.near_clip;
            far_clip = orthographic.far_clip;
        }
        result.depth = forward;
        result.in_front = forward >= 0;
        if (!result.in_front)
            return Result::success(result);
        const double aspect = double{view.viewport.width} / view.viewport.height;
        result.position = output_position(
            view.viewport, {static_cast<float>((along(0) / (half_height * aspect) + 1) / 2),
                            static_cast<float>((1 - along(1) / half_height) / 2)});
        result.inside =
            forward >= near_clip && forward <= far_clip && view.viewport.contains(*result.position);
    }
    result.uv = relative(view.viewport, *result.position);
    if (!finite(*result.position) || !finite(*result.uv))
        return Result::failure(StageOutputFailure::InvalidPoint);
    return Result::success(result);
}

Result<SpatialRay, StageOutputFailure> stage_output_ray(const StageOutputView& view, Vec2 position)
{
    using Result = core::Result<SpatialRay, StageOutputFailure>;
    if (std::holds_alternative<Canvas2D>(view.projection))
        return Result::failure(StageOutputFailure::RequiresWorld);
    if (!view.viewport.contains(position))
        return Result::failure(StageOutputFailure::PointOutside);
    const auto ray = camera_ray(view.projection, view.camera_world, view.viewport, position);
    return ray ? Result::success(*ray) : Result::failure(StageOutputFailure::Unavailable);
}

Result<Vec2, StageOutputFailure> stage_output_canvas_point(const StageOutputView& view,
                                                           Vec2 position, CanvasDepth depth)
{
    using Result = core::Result<Vec2, StageOutputFailure>;
    const auto* canvas = std::get_if<Canvas2D>(&view.projection);
    if (!canvas)
        return Result::failure(StageOutputFailure::RequiresCanvas);
    if (!view.viewport.contains(position))
        return Result::failure(StageOutputFailure::PointOutside);
    if (const auto point = canvas_point(*canvas, view.camera_world, view.viewport, position,
                                        depth.zpos, depth.zzoom))
        return Result::success(*point);
    return Result::failure(canvas_view_matrix(*canvas, view.camera_world, view.viewport, 0, true)
                               ? StageOutputFailure::InvalidParallax
                               : StageOutputFailure::Unavailable);
}

} // namespace noveltea::core
