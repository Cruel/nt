#include "noveltea/core/acoustic_evaluator.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace noveltea::core {
namespace {

// Double precision keeps 100 km squared distances and tiny depths finite.
struct Vector {
    double x = 0, y = 0, z = 0;
};

Vector cross(Vector a, Vector b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

double dot(Vector a, Vector b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

double length(Vector v) { return std::hypot(v.x, v.y, v.z); }

bool finite(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

bool in_range(float value, float low, float high) { return value >= low && value <= high; }

double smoothstep(double edge, double value)
{
    const double t = std::clamp(value / edge, 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

struct Rotation {
    Vector axis;
    double w = 1;

    [[nodiscard]] Vector apply(Vector v) const
    {
        const auto t = cross(axis, v);
        const auto u = cross(axis, t);
        return {v.x + 2 * (w * t.x + u.x), v.y + 2 * (w * t.y + u.y), v.z + 2 * (w * t.z + u.z)};
    }
    [[nodiscard]] Rotation inverse() const { return {{-axis.x, -axis.y, -axis.z}, w}; }
};

std::optional<Rotation> rotation_of(Quaternion q)
{
    const double norm = std::hypot(std::hypot(double{q.x}, double{q.y}, double{q.z}), double{q.w});
    if (!std::isfinite(norm) || norm < 1e-6)
        return std::nullopt;
    return Rotation{{q.x / norm, q.y / norm, q.z / norm}, q.w / norm};
}

bool valid_viewport(Rect viewport)
{
    return std::isfinite(viewport.x) && std::isfinite(viewport.y) &&
           std::isfinite(viewport.width) && viewport.width > 0 && std::isfinite(viewport.height) &&
           viewport.height > 0;
}

std::optional<double> canvas_pan(const AcousticSource& source, const AcousticListener& listener,
                                 const Canvas2D& canvas)
{
    const auto camera =
        local_matrix({.position = listener.pose.position, .rotation = listener.pose.rotation});
    if (!camera)
        return std::nullopt;
    const auto view = canvas_view_matrix(canvas, *camera, listener.viewport, source.canvas->zpos,
                                         source.canvas->zzoom);
    if (!view)
        return std::nullopt;
    const auto point = transform_point(*view, source.pose.position);
    if (!std::isfinite(point.x))
        return std::nullopt;
    const double half_width = listener.viewport.width / 2.0;
    return (point.x - (listener.viewport.x + half_width)) / half_width;
}

// `relative` is in the listener frame; forward depth is -relative.z.
double projected_pan(Vector relative, double distance, const AcousticListener& listener)
{
    const double aspect = double{listener.viewport.width} / listener.viewport.height;
    if (const auto* lens = std::get_if<Orthographic3D>(&listener.projection))
        return 2 * relative.x / (lens->vertical_size * aspect);

    const auto& lens = std::get<Perspective3D>(listener.projection);
    const double near_clip = lens.near_clip;
    const double directional = relative.x / (std::max)(distance, (std::max)(near_clip, 0.25));
    const double depth = -relative.z;
    if (depth <= 0)
        return directional;
    const double extent = std::tan(lens.vertical_fov_degrees * std::numbers::pi / 360) * aspect;
    // Clamp before blending, or a tiny depth would drown out the directional term.
    const double projected = std::clamp(relative.x / (extent * depth), -1.0, 1.0);
    if (depth >= near_clip)
        return projected;
    return std::lerp(directional, projected, smoothstep(near_clip, depth));
}

double distance_gain(const AcousticAttenuation& a, double distance)
{
    const double min = a.min_distance, max = a.max_distance;
    const double clamped = std::clamp(distance, min, max);
    const double ratio = clamped / min;
    switch (a.model) {
    case AcousticFalloff::Inverse:
        return 1 / (1 + a.rolloff * (ratio - 1));
    case AcousticFalloff::Linear:
        return std::clamp(1 - a.rolloff * (clamped - min) / (max - min), 0.0, 1.0);
    case AcousticFalloff::Exponential:
        return std::pow(ratio, -double{a.rolloff});
    }
    return 0;
}

double cone_gain(const AcousticSource& source, const Rotation& rotation, Vector to_listener,
                 double distance)
{
    if (distance == 0)
        return 1;
    const auto forward = rotation.apply({0, 0, -1});
    // atan2 stays exact at the axis-aligned boundaries where acos loses precision.
    const double angle =
        (std::min)(std::atan2(length(cross(forward, to_listener)), dot(forward, to_listener)) *
                       180 / std::numbers::pi,
                   180.0);
    const double inner = source.cone.inner_degrees / 2.0, outer = source.cone.outer_degrees / 2.0;
    double angular = 1;
    if (angle > inner)
        angular = angle >= outer ? source.cone.outer_gain
                                 : std::lerp(1.0, double{source.cone.outer_gain},
                                             (angle - inner) / (outer - inner));
    return std::lerp(1.0, angular, smoothstep(source.attenuation.min_distance, distance));
}

} // namespace

std::optional<AcousticPose> acoustic_pose(const Mat4& world, Vec3 local_origin)
{
    const auto pose = camera_world_pose(world);
    const auto position = transform_point(world, local_origin);
    if (!pose || !finite(position))
        return std::nullopt;
    return AcousticPose{position, pose->rotation};
}

bool valid_attenuation(const AcousticAttenuation& a)
{
    return a.model <= AcousticFalloff::Exponential && a.min_distance > 0 &&
           a.min_distance < a.max_distance && a.max_distance <= max_acoustic_distance &&
           in_range(a.rolloff, 0, max_acoustic_rolloff) &&
           (!a.silence_distance ||
            (std::isfinite(*a.silence_distance) && *a.silence_distance > a.max_distance));
}

bool valid_cone(const AcousticCone& cone)
{
    return cone.inner_degrees >= 0 && cone.inner_degrees <= cone.outer_degrees &&
           cone.outer_degrees <= 360 && in_range(cone.outer_gain, 0, 1);
}

std::optional<AcousticResult> evaluate_acoustics(const AcousticSource& source,
                                                 const std::optional<AcousticListener>& listener,
                                                 float stage_audibility, float transition_gain)
{
    const auto source_rotation = rotation_of(source.pose.rotation);
    if (!source_rotation || !finite(source.pose.position) || source.mode > AcousticMode::Spatial ||
        !valid_attenuation(source.attenuation) || !valid_cone(source.cone) ||
        !in_range(source.numeric_pan, -1, 1) ||
        (source.mode == AcousticMode::Spatial && source.numeric_pan != 0) ||
        !in_range(stage_audibility, 0, 1) || !in_range(transition_gain, 0, 1))
        return std::nullopt;

    AcousticResult result{.effective_mode = source.canvas ? AcousticMode::Pan : source.mode};
    if (!listener) {
        result.gains = {0, 0};
        return result;
    }
    const auto listener_rotation = rotation_of(listener->pose.rotation);
    if (!listener_rotation || !finite(listener->pose.position) ||
        source.canvas.has_value() != std::holds_alternative<Canvas2D>(listener->projection) ||
        !valid_projection(listener->projection) || !valid_viewport(listener->viewport))
        return std::nullopt;

    double pan = 0;
    if (const auto* canvas = std::get_if<Canvas2D>(&listener->projection)) {
        const auto projected = canvas_pan(source, *listener, *canvas);
        if (!projected)
            return std::nullopt;
        pan = *projected;
    } else {
        const auto& from = listener->pose.position;
        const auto& to = source.pose.position;
        const Vector world{double{to.x} - from.x, double{to.y} - from.y, double{to.z} - from.z};
        const double distance = length(world);
        const auto relative = listener_rotation->inverse().apply(world);
        result.distance = static_cast<float>(distance);
        if (source.mode == AcousticMode::Pan) {
            pan = projected_pan(relative, distance, *listener);
        } else {
            const auto& attenuation = source.attenuation;
            pan = 0.8 *
                  std::clamp(relative.x / (std::max)(distance, double{attenuation.min_distance}),
                             -1.0, 1.0);
            result.distance_gain = static_cast<float>(distance_gain(attenuation, distance));
            result.cone_gain = static_cast<float>(
                cone_gain(source, *source_rotation, {-world.x, -world.y, -world.z}, distance));
            if (attenuation.silence_distance)
                result.cutoff_gain = static_cast<float>(
                    1 - smoothstep(double{*attenuation.silence_distance} - attenuation.max_distance,
                                   distance - attenuation.max_distance));
        }
    }
    // Clamp the projection first so numeric pan still moves a source beyond the frame edge.
    result.pan =
        static_cast<float>(std::clamp(std::clamp(pan, -1.0, 1.0) + source.numeric_pan, -1.0, 1.0));
    const float weight = result.distance_gain * result.cone_gain * result.cutoff_gain *
                         stage_audibility * transition_gain;
    const auto balance = balance_gains(result.pan);
    result.gains = {balance.left * weight, balance.right * weight};
    return result;
}

} // namespace noveltea::core
