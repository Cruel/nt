#include "noveltea/core/spatial_math.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <type_traits>
#include <utility>

namespace noveltea::core {
namespace {

constexpr float epsilon = 1e-6f;

bool finite(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 subtract(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 scaled(Vec3 v, float s) { return {v.x * s, v.y * s, v.z * s}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
std::optional<Vec3> unit(Vec3 v)
{
    const float length = std::sqrt(dot(v, v));
    if (!std::isfinite(length) || length < epsilon)
        return std::nullopt;
    return scaled(v, 1 / length);
}

float dot(Quaternion a, Quaternion b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }

std::optional<Quaternion> unit(Quaternion q)
{
    const float length = std::sqrt(dot(q, q));
    if (!std::isfinite(length) || length < epsilon)
        return std::nullopt;
    return Quaternion{q.x / length, q.y / length, q.z / length, q.w / length};
}

Quaternion product(Quaternion a, Quaternion b)
{
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Mat4 basis(Vec3 x, Vec3 y, Vec3 z, Vec3 position)
{
    return {x.x, x.y, x.z, 0, y.x,        y.y,        y.z,        0,
            z.x, z.y, z.z, 0, position.x, position.y, position.z, 1};
}

Vec3 column(const Mat4& m, int i) { return {m[i * 4], m[i * 4 + 1], m[i * 4 + 2]}; }

bool affine(const Mat4& m)
{
    return std::all_of(m.begin(), m.end(), [](float v) { return std::isfinite(v); }) && m[3] == 0 &&
           m[7] == 0 && m[11] == 0 && m[15] == 1;
}

void apply_override(Transform& transform, const TransformOverride& layer)
{
    if (layer.position)
        transform.position = *layer.position;
    if (layer.rotation)
        transform.rotation = *layer.rotation;
    if (layer.scale)
        transform.scale = *layer.scale;
    if (layer.pivot)
        transform.pivot = *layer.pivot;
    if (layer.billboard)
        transform.billboard = *layer.billboard;
}

bool valid_viewport(Rect viewport, Vec2 pointer)
{
    return std::isfinite(viewport.x) && std::isfinite(viewport.y) && std::isfinite(pointer.x) &&
           std::isfinite(pointer.y) && std::isfinite(viewport.width) &&
           std::isfinite(viewport.height) && viewport.width > 0 && viewport.height > 0 &&
           viewport.contains(pointer);
}

std::optional<Mat4> camera_pose(const Mat4& world)
{
    if (!inverse_affine(world))
        return std::nullopt;
    auto forward = unit(column(world, 2));
    if (!forward)
        return std::nullopt;
    auto right = unit(cross(column(world, 1), *forward));
    if (!right)
        return std::nullopt;
    return basis(*right, cross(*forward, *right), *forward, column(world, 3));
}

// Orthographic navigation changes magnification without moving the eye. Give
// the workspace depth on both sides of that eye, preserving its XY projection.
std::pair<float, float> orthographic_depth(const Orthographic3D& lens, Rect viewport)
{
    if (!lens.workspace_depth)
        return {lens.near_clip, lens.far_clip};
    const float extent =
        std::max(80.f, 2 * lens.vertical_size * std::max(1.f, viewport.width / viewport.height));
    return {-extent, std::max(extent, lens.far_clip)};
}

bool valid_ray(const SpatialRay& ray)
{
    return finite(ray.origin) && finite(ray.direction) &&
           std::abs(dot(ray.direction, ray.direction) - 1) < 1e-4f &&
           std::isfinite(ray.minimum_distance) && std::isfinite(ray.maximum_distance) &&
           ray.minimum_distance >= 0 && ray.minimum_distance <= ray.maximum_distance;
}

std::optional<SpatialIntersection> intersection(const SpatialRay& ray, const Mat4& inverse, float t,
                                                Vec3 local_normal, std::optional<Vec2> uv)
{
    if (!std::isfinite(t) || t < ray.minimum_distance || t > ray.maximum_distance)
        return std::nullopt;
    const auto world = add(ray.origin, scaled(ray.direction, t));
    // Normals use inverse transpose, including nonuniform and mirrored scale.
    auto normal =
        unit(Vec3{dot(column(inverse, 0), local_normal), dot(column(inverse, 1), local_normal),
                  dot(column(inverse, 2), local_normal)});
    return SpatialIntersection{transform_point(inverse, world), world, t, uv, normal};
}

// Each libm rounds its own std::atan2. This one uses only operations that IEEE 754 rounds exactly,
// and the pragmas stop a compiler from fusing them on targets with FMA.
double portable_atan2(double y, double x)
{
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif
    const double ax = std::abs(x), ay = std::abs(y);
    const double larger = std::max(ax, ay);
    if (larger == 0)
        return 0;
    // Two half-angle steps bring the tangent below 0.2, where 12 series terms reach double
    // precision.
    double t = std::min(ax, ay) / larger;
    for (int i = 0; i < 2; ++i)
        t = t / (1 + std::sqrt(1 + t * t));
    const double square = t * t;
    double series = 0;
    for (int k = 11; k >= 0; --k)
        series = 1.0 / (2 * k + 1) - square * series;
    double angle = 4 * (t * series);
    if (ay > ax)
        angle = std::numbers::pi / 2 - angle;
    if (x < 0)
        angle = std::numbers::pi - angle;
    return y < 0 ? -angle : angle;
}

struct SineCosine {
    double sine;
    double cosine;
};

// Portable for the same reason as portable_atan2. std::fmod is exact by definition.
SineCosine portable_half_angle(float degrees)
{
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif
    if (!std::isfinite(degrees))
        return {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN()};
    const double half = std::fmod(static_cast<double>(degrees), 720.0) / 2;
    const double quarter = std::floor(half / 90 + 0.5);
    // At most 45 degrees remain, where 9 series terms reach double precision.
    const double t = (half - quarter * 90) * (std::numbers::pi / 180);
    const double square = t * t;
    double sine = 1, cosine = 1;
    for (int k = 8; k >= 1; --k) {
        sine = 1 - square * sine / (2 * k * (2 * k + 1));
        cosine = 1 - square * cosine / (2 * k * (2 * k - 1));
    }
    sine *= t;
    switch ((static_cast<int>(quarter) % 4 + 4) % 4) {
    case 1:
        return {cosine, -sine};
    case 2:
        return {-sine, -cosine};
    case 3:
        return {-cosine, sine};
    default:
        return {sine, cosine};
    }
}

} // namespace

Vec3 canonical_euler_yxz_degrees(Quaternion rotation)
{
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif
    const double x = rotation.x, y = rotation.y, z = rotation.z, w = rotation.w;
    const double norm = x * x + y * y + z * z + w * w;
    if (!std::isfinite(norm) || norm == 0)
        return {};
    // Entries of the normalized rotation matrix, 1-based row and column. Each one is a sum of
    // products of two components, so q and -q agree exactly.
    const double s = 2 / norm;
    const double r11 = 1 - s * (y * y + z * z), r13 = s * (x * z + y * w);
    const double r21 = s * (x * y + z * w), r22 = 1 - s * (x * x + z * z);
    const double r23 = s * (y * z - x * w);
    const double r31 = s * (x * z - y * w), r33 = 1 - s * (x * x + y * y);
    const auto degrees = [](double radians) {
        return static_cast<float>(radians * (180 / std::numbers::pi));
    };
    // Wraps after rounding, because an angle just below 180 can round up to it.
    const auto turn = [&](double radians) {
        const float value = degrees(radians);
        return value >= 180 ? value - 360 : value + 0.0f;
    };
    const double c2 = r21 * r21 + r22 * r22;
    if (c2 > 1e-10)
        return {degrees(portable_atan2(-r23, std::sqrt(c2))) + 0.0f, turn(portable_atan2(r13, r33)),
                turn(portable_atan2(r21, r22))};
    return {-r23 < 0 ? -90.0f : 90.0f, turn(portable_atan2(-r31, r11)), 0};
}

Quaternion euler_yxz_degrees(Vec3 degrees)
{
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif
    const auto x = portable_half_angle(degrees.x), y = portable_half_angle(degrees.y),
               z = portable_half_angle(degrees.z);
    // Y * X, then * Z.
    const double yx_x = y.cosine * x.sine, yx_y = y.sine * x.cosine;
    const double yx_z = -(y.sine * x.sine), yx_w = y.cosine * x.cosine;
    return {static_cast<float>(yx_x * z.cosine + yx_y * z.sine),
            static_cast<float>(yx_y * z.cosine - yx_x * z.sine),
            static_cast<float>(yx_w * z.sine + yx_z * z.cosine),
            static_cast<float>(yx_w * z.cosine - yx_z * z.sine)};
}

Quaternion slerp(Quaternion a, Quaternion b, float fraction)
{
    const auto na = unit(a), nb = unit(b);
    if (!na || !nb || !std::isfinite(fraction))
        return {0, 0, 0, 0}; // Rejected by transform evaluation.
    a = *na;
    b = *nb;
    float cosine = dot(a, b);
    if (cosine < 0) {
        b = {-b.x, -b.y, -b.z, -b.w};
        cosine = -cosine;
    }
    fraction = std::clamp(fraction, 0.0f, 1.0f);
    float wa = 1 - fraction, wb = fraction;
    if (cosine < .9995f) {
        const float angle = std::acos(std::clamp(cosine, 0.0f, 1.0f));
        wa = std::sin(wa * angle) / std::sin(angle);
        wb = std::sin(wb * angle) / std::sin(angle);
    }
    return *unit(Quaternion{wa * a.x + wb * b.x, wa * a.y + wb * b.y, wa * a.z + wb * b.z,
                            wa * a.w + wb * b.w});
}

Mat4 multiply(const Mat4& a, const Mat4& b)
{
    Mat4 result{};
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            for (int k = 0; k < 4; ++k)
                result[c * 4 + r] += a[k * 4 + r] * b[c * 4 + k];
    return result;
}

std::optional<Transform> camera_world_pose(const Mat4& world)
{
    const auto pose = camera_pose(world);
    if (!pose)
        return std::nullopt;
    const auto& m = *pose;
    Quaternion q;
    const float trace = m[0] + m[5] + m[10];
    if (trace > 0) {
        const float s = 2 * std::sqrt(1 + trace);
        q = {(m[6] - m[9]) / s, (m[8] - m[2]) / s, (m[1] - m[4]) / s, s / 4};
    } else if (m[0] >= m[5] && m[0] >= m[10]) {
        const float s = 2 * std::sqrt(1 + m[0] - m[5] - m[10]);
        q = {s / 4, (m[4] + m[1]) / s, (m[8] + m[2]) / s, (m[6] - m[9]) / s};
    } else if (m[5] >= m[10]) {
        const float s = 2 * std::sqrt(1 + m[5] - m[0] - m[10]);
        q = {(m[4] + m[1]) / s, s / 4, (m[9] + m[6]) / s, (m[8] - m[2]) / s};
    } else {
        const float s = 2 * std::sqrt(1 + m[10] - m[0] - m[5]);
        q = {(m[8] + m[2]) / s, (m[9] + m[6]) / s, s / 4, (m[1] - m[4]) / s};
    }
    const auto rotation = unit(q);
    if (!rotation)
        return std::nullopt;
    return Transform{.position = column(m, 3), .rotation = *rotation};
}

std::optional<CameraProjection> interpolate_camera_projection(const CameraProjection& source,
                                                              const CameraProjection& target,
                                                              float progress)
{
    if (source.index() != target.index() || !std::isfinite(progress) || !valid_projection(source) ||
        !valid_projection(target))
        return std::nullopt;
    const float t = std::clamp(progress, 0.0f, 1.0f);
    return std::visit(
        [&](const auto& a) -> CameraProjection {
            using T = std::decay_t<decltype(a)>;
            const auto& b = std::get<T>(target);
            if constexpr (std::is_same_v<T, Canvas2D>)
                return Canvas2D{
                    {std::lerp(a.reference_size.width, b.reference_size.width, t),
                     std::lerp(a.reference_size.height, b.reference_size.height, t)},
                    std::lerp(a.zoom, b.zoom, t),
                    std::lerp(a.parallax_reference_distance, b.parallax_reference_distance, t)};
            else if constexpr (std::is_same_v<T, Perspective3D>)
                return Perspective3D{std::lerp(a.vertical_fov_degrees, b.vertical_fov_degrees, t),
                                     std::lerp(a.near_clip, b.near_clip, t),
                                     std::lerp(a.far_clip, b.far_clip, t)};
            else
                return Orthographic3D{std::lerp(a.vertical_size, b.vertical_size, t),
                                      std::lerp(a.near_clip, b.near_clip, t),
                                      std::lerp(a.far_clip, b.far_clip, t)};
        },
        source);
}

Vec3 transform_vector(const Mat4& m, Vec3 v)
{
    return add(add(scaled(column(m, 0), v.x), scaled(column(m, 1), v.y)),
               scaled(column(m, 2), v.z));
}

Vec3 transform_point(const Mat4& m, Vec3 v) { return add(transform_vector(m, v), column(m, 3)); }

std::optional<Mat4> inverse_affine(const Mat4& m)
{
    if (!affine(m))
        return std::nullopt;
    const auto x = column(m, 0), y = column(m, 1), z = column(m, 2);
    const auto row0 = cross(y, z), row1 = cross(z, x), row2 = cross(x, y);
    const float determinant = dot(x, row0);
    const float scale = std::sqrt(dot(x, x)) * std::sqrt(dot(y, y)) * std::sqrt(dot(z, z));
    if (!std::isfinite(determinant) || !std::isfinite(scale) || scale == 0 ||
        std::abs(determinant) <= epsilon * scale)
        return std::nullopt;
    auto inverse = basis(scaled({row0.x, row1.x, row2.x}, 1 / determinant),
                         scaled({row0.y, row1.y, row2.y}, 1 / determinant),
                         scaled({row0.z, row1.z, row2.z}, 1 / determinant), {});
    const auto offset = transform_vector(inverse, scaled(column(m, 3), -1));
    inverse[12] = offset.x;
    inverse[13] = offset.y;
    inverse[14] = offset.z;
    return affine(inverse) ? std::optional{inverse} : std::nullopt;
}

std::optional<Mat4> local_matrix(const Transform& t)
{
    const auto q = unit(t.rotation);
    if (!q || !finite(t.position) || !finite(t.scale) || !finite(t.pivot) ||
        std::abs(t.scale.x) < epsilon || std::abs(t.scale.y) < epsilon ||
        std::abs(t.scale.z) < epsilon)
        return std::nullopt;
    const auto rotate = [&](Vec3 v) {
        Vec3 u{q->x, q->y, q->z};
        const auto uv = cross(u, v);
        return add(v, scaled(add(scaled(uv, q->w), cross(u, uv)), 2));
    };
    auto m =
        basis(rotate({t.scale.x, 0, 0}), rotate({0, t.scale.y, 0}), rotate({0, 0, t.scale.z}), {});
    // Position denotes the location of the local pivot: T(position) R S T(-pivot).
    const auto offset = subtract(t.position, transform_vector(m, t.pivot));
    m[12] = offset.x;
    m[13] = offset.y;
    m[14] = offset.z;
    return inverse_affine(m) ? std::optional{m} : std::nullopt;
}

const char* aim_failure_code(AimFailure failure)
{
    switch (failure) {
    case AimFailure::InvalidInput:
        return "spatial.invalid_look_at_target";
    case AimFailure::SingularParent:
        return "spatial.look_at_singular_parent";
    case AimFailure::CoincidentTarget:
        return "spatial.look_at_coincident";
    case AimFailure::InvalidUp:
        return "spatial.invalid_look_at_up";
    case AimFailure::CollinearUp:
        return "spatial.look_at_collinear_up";
    case AimFailure::Unsatisfied:
        break;
    }
    return "spatial.look_at_unsatisfied";
}

AimSolution solve_aim(const Transform& local, const Mat4& parent, Vec3 world_target, Vec3 world_up)
{
    const auto fail = [](AimFailure failure) { return AimSolution{{}, failure}; };
    if (!finite(world_target) || !finite(local.position))
        return fail(AimFailure::InvalidInput);
    const auto up_scale =
        std::max({std::abs(world_up.x), std::abs(world_up.y), std::abs(world_up.z)});
    if (!finite(world_up) || up_scale == 0)
        return fail(AimFailure::InvalidUp);
    // Normalized by the largest component first, so a tiny or huge up keeps its direction.
    const auto up = unit(Vec3{world_up.x / up_scale, world_up.y / up_scale, world_up.z / up_scale});
    if (!up)
        return fail(AimFailure::InvalidUp);
    const auto inverse = inverse_affine(parent);
    if (!inverse)
        return fail(AimFailure::SingularParent);
    // Position places the pivot, so the pivot stays there whatever the rotation.
    const auto origin = transform_point(parent, local.position);
    const auto toward = subtract(world_target, origin);
    const auto extent =
        std::max({1.0f, std::abs(origin.x), std::abs(origin.y), std::abs(origin.z),
                  std::abs(world_target.x), std::abs(world_target.y), std::abs(world_target.z)});
    const auto distance = std::sqrt(dot(toward, toward));
    if (!std::isfinite(distance))
        return fail(AimFailure::InvalidInput);
    if (distance <= epsilon * extent)
        return fail(AimFailure::CoincidentTarget);
    const auto forward = scaled(toward, 1 / distance);
    constexpr float minimum_up_angle = 1e-4f;
    const auto right = cross(forward, *up);
    const auto sine = std::sqrt(dot(right, right));
    if (sine < minimum_up_angle)
        return fail(AimFailure::CollinearUp);
    const auto level_up = cross(scaled(right, 1 / sine), forward);

    // The parent may shear these, so level them again in its space. Up can shift along the aim
    // without rolling the view. A negative scale flips the axis that the rotation has to supply.
    const auto back = unit(transform_vector(*inverse, scaled(forward, local.scale.z < 0 ? 1 : -1)));
    const auto raised =
        unit(transform_vector(*inverse, scaled(level_up, local.scale.y < 0 ? -1 : 1)));
    if (!back || !raised)
        return fail(AimFailure::Unsatisfied);
    const auto local_up = unit(subtract(*raised, scaled(*back, dot(*raised, *back))));
    if (!local_up)
        return fail(AimFailure::Unsatisfied);
    const auto pose = camera_world_pose(basis(cross(*local_up, *back), *local_up, *back, {}));
    if (!pose)
        return fail(AimFailure::Unsatisfied);

    auto aimed = local;
    aimed.rotation = pose->rotation;
    aimed.billboard = Billboard::None;
    const auto matrix = local_matrix(aimed);
    const auto view = matrix ? camera_pose(multiply(parent, *matrix)) : std::nullopt;
    constexpr float tolerance = 1e-3f;
    const auto off = [](Vec3 a, Vec3 b) {
        const auto difference = subtract(a, b);
        return std::sqrt(dot(difference, difference));
    };
    if (!view || !(off(scaled(column(*view, 2), -1), forward) <= tolerance) ||
        !(off(column(*view, 1), level_up) <= tolerance))
        return fail(AimFailure::Unsatisfied);
    return {pose->rotation};
}

std::optional<EvaluatedTransform> evaluate_transform(const Transform& authored,
                                                     const TransformOverride& desired,
                                                     const TransformOverride& finite_operation,
                                                     const TransformOverride& disposable,
                                                     const Mat4& parent)
{
    return evaluate_transform(authored, desired, {}, finite_operation, {}, disposable, parent);
}

std::optional<EvaluatedTransform> evaluate_transform(const Transform& authored,
                                                     const TransformOverride& desired,
                                                     const TransformOverride& motion_replace,
                                                     const TransformOverride& finite_operation,
                                                     const TransformOverride& motion_additive,
                                                     const TransformOverride& disposable,
                                                     const Mat4& parent)
{
    return evaluate_transform(authored, desired, motion_replace, finite_operation, motion_additive,
                              disposable, {}, parent);
}

std::optional<EvaluatedTransform>
evaluate_transform(const Transform& authored, const TransformOverride& desired,
                   const TransformOverride& motion_replace,
                   const TransformOverride& finite_operation,
                   const TransformOverride& motion_additive, const TransformOverride& disposable,
                   const TransformOverride& controller, const Mat4& parent)
{
    Transform local = authored;
    apply_override(local, desired);
    apply_override(local, motion_replace);
    apply_override(local, finite_operation);
    if (motion_additive.pivot || motion_additive.billboard)
        return std::nullopt;
    if (motion_additive.position)
        local.position = add(local.position, *motion_additive.position);
    if (motion_additive.rotation) {
        const auto base = unit(local.rotation);
        const auto delta = unit(*motion_additive.rotation);
        if (!base || !delta)
            return std::nullopt;
        const auto rotation = unit(product(*base, *delta));
        if (!rotation)
            return std::nullopt;
        local.rotation = *rotation;
    }
    if (motion_additive.scale) {
        const auto scale = *motion_additive.scale;
        local.scale = {local.scale.x * scale.x, local.scale.y * scale.y, local.scale.z * scale.z};
    }
    if ((motion_additive.position || motion_additive.rotation || motion_additive.scale) &&
        !local_matrix(local))
        return std::nullopt;
    apply_override(local, disposable);
    apply_override(local, controller);
    const auto matrix = local_matrix(local);
    if (!matrix || !inverse_affine(parent))
        return std::nullopt;
    const auto world = multiply(parent, *matrix);
    if (!inverse_affine(world))
        return std::nullopt;
    return EvaluatedTransform{local, world};
}

std::string_view camera_lens_name(CameraLensKind kind) noexcept
{
    switch (kind) {
    case CameraLensKind::Zoom:
        return "zoom";
    case CameraLensKind::FovDeg:
        return "fovDeg";
    case CameraLensKind::VerticalSize:
        return "verticalSize";
    }
    return {};
}

std::optional<CameraLensKind> camera_lens_kind(std::string_view name) noexcept
{
    for (const auto kind :
         {CameraLensKind::Zoom, CameraLensKind::FovDeg, CameraLensKind::VerticalSize})
        if (camera_lens_name(kind) == name)
            return kind;
    return std::nullopt;
}

bool valid_camera_lens(const CameraLens& lens) noexcept
{
    return !camera_lens_name(lens.kind).empty() && std::isfinite(lens.value) && lens.value > 0 &&
           (lens.kind != CameraLensKind::FovDeg || lens.value < 180);
}

CameraLens camera_lens(const CameraProjection& projection) noexcept
{
    if (const auto* canvas = std::get_if<Canvas2D>(&projection))
        return {CameraLensKind::Zoom, canvas->zoom};
    if (const auto* perspective = std::get_if<Perspective3D>(&projection))
        return {CameraLensKind::FovDeg, perspective->vertical_fov_degrees};
    return {CameraLensKind::VerticalSize, std::get_if<Orthographic3D>(&projection)->vertical_size};
}

bool set_camera_lens(CameraProjection& projection, const CameraLens& lens) noexcept
{
    if (camera_lens(projection).kind != lens.kind)
        return false;
    if (auto* canvas = std::get_if<Canvas2D>(&projection))
        canvas->zoom = lens.value;
    else if (auto* perspective = std::get_if<Perspective3D>(&projection))
        perspective->vertical_fov_degrees = lens.value;
    else
        std::get_if<Orthographic3D>(&projection)->vertical_size = lens.value;
    return true;
}

bool valid_projection(const CameraProjection& projection)
{
    return std::visit(
        [](const auto& p) {
            using T = std::decay_t<decltype(p)>;
            const auto positive = [](float v) { return std::isfinite(v) && v > 0; };
            if constexpr (std::is_same_v<T, Canvas2D>) {
                return positive(p.reference_size.width) && positive(p.reference_size.height) &&
                       positive(p.zoom) && positive(p.parallax_reference_distance);
            } else {
                if (!positive(p.near_clip) || !positive(p.far_clip) || p.near_clip >= p.far_clip)
                    return false;
                if constexpr (std::is_same_v<T, Orthographic3D>)
                    return positive(p.vertical_size);
                else
                    return positive(p.vertical_fov_degrees) && p.vertical_fov_degrees < 180;
            }
        },
        projection);
}

Mat4 projection_for_clip_depth(const Mat4& canonical, ClipDepthRange range)
{
    if (range == ClipDepthRange::NegativeOneToOne)
        return canonical;
    auto result = canonical;
    for (std::size_t column = 0; column < 4; ++column)
        result[column * 4 + 2] = (canonical[column * 4 + 2] + canonical[column * 4 + 3]) * .5f;
    return result;
}

std::optional<CameraMatrices> camera_matrices(const CameraProjection& projection,
                                              const Mat4& camera_world, Rect viewport)
{
    if (!valid_projection(projection) || !valid_viewport(viewport, {viewport.x, viewport.y}))
        return std::nullopt;
    const auto pose = camera_pose(camera_world);
    if (!pose)
        return std::nullopt;
    const auto view = inverse_affine(*pose);
    if (!view)
        return std::nullopt;
    const float aspect = viewport.width / viewport.height;
    Mat4 matrix{};
    if (const auto* p = std::get_if<Perspective3D>(&projection)) {
        const float cotangent =
            1 / std::tan(p->vertical_fov_degrees * std::numbers::pi_v<float> / 360);
        const float depth = p->far_clip - p->near_clip;
        matrix = {cotangent / aspect,
                  0,
                  0,
                  0,
                  0,
                  cotangent,
                  0,
                  0,
                  0,
                  0,
                  -(p->far_clip + p->near_clip) / depth,
                  -1,
                  0,
                  0,
                  -2 * p->far_clip * p->near_clip / depth,
                  0};
    } else if (const auto* p = std::get_if<Orthographic3D>(&projection)) {
        const auto [near_clip, far_clip] = orthographic_depth(*p, viewport);
        const float depth = far_clip - near_clip;
        matrix = {2 / (p->vertical_size * aspect),
                  0,
                  0,
                  0,
                  0,
                  2 / p->vertical_size,
                  0,
                  0,
                  0,
                  0,
                  -2 / depth,
                  0,
                  0,
                  0,
                  -(far_clip + near_clip) / depth,
                  1};
    } else {
        return std::nullopt;
    }
    if (!std::all_of(matrix.begin(), matrix.end(), [](float v) { return std::isfinite(v); }))
        return std::nullopt;
    return CameraMatrices{*view, matrix};
}

std::optional<SpatialRay> camera_ray(const CameraProjection& projection, const Mat4& camera_world,
                                     Rect viewport, Vec2 pointer)
{
    if (!valid_projection(projection) || !valid_viewport(viewport, pointer))
        return std::nullopt;
    const auto pose = camera_pose(camera_world);
    if (!pose)
        return std::nullopt;
    const float x =
        (2 * (pointer.x - viewport.x) / viewport.width - 1) * viewport.width / viewport.height;
    const float y = 1 - 2 * (pointer.y - viewport.y) / viewport.height;
    if (const auto* p = std::get_if<Perspective3D>(&projection)) {
        const float extent = std::tan(p->vertical_fov_degrees * std::numbers::pi_v<float> / 360);
        const auto local = unit(Vec3{x * extent, y * extent, -1});
        if (!local)
            return std::nullopt;
        const SpatialRay ray{column(*pose, 3), transform_vector(*pose, *local),
                             p->near_clip / -local->z, p->far_clip / -local->z};
        return valid_ray(ray) ? std::optional{ray} : std::nullopt;
    }
    if (const auto* p = std::get_if<Orthographic3D>(&projection)) {
        const auto [near_clip, far_clip] = orthographic_depth(*p, viewport);
        // Keep SpatialRay distances nonnegative even for a signed workspace depth interval.
        const float offset = std::min(0.f, near_clip);
        const SpatialRay ray{
            transform_point(*pose, {x * p->vertical_size / 2, y * p->vertical_size / 2, -offset}),
            transform_vector(*pose, {0, 0, -1}), near_clip - offset, far_clip - offset};
        return valid_ray(ray) ? std::optional{ray} : std::nullopt;
    }
    return std::nullopt;
}

std::optional<Vec2> canvas_point(const Canvas2D& p, const Mat4& camera_world, Rect viewport,
                                 Vec2 pointer, float zpos, bool zzoom)
{
    if (!valid_viewport(viewport, pointer))
        return std::nullopt;
    const auto view = canvas_view_matrix(p, camera_world, viewport, zpos, zzoom);
    if (!view)
        return std::nullopt;
    const auto inverse = inverse_affine(*view);
    if (!inverse)
        return std::nullopt;
    const auto point = transform_point(*inverse, {pointer.x, pointer.y, 0});
    return finite(point) ? std::optional{Vec2{point.x, point.y}} : std::nullopt;
}

std::optional<Mat4> canvas_view_matrix(const Canvas2D& p, const Mat4& camera_world, Rect viewport,
                                       float zpos, bool zzoom)
{
    if (!valid_projection(p) || !valid_viewport(viewport, {viewport.x, viewport.y}) ||
        !std::isfinite(zpos) || p.parallax_reference_distance + zpos <= epsilon)
        return std::nullopt;
    const auto pose = camera_pose(camera_world);
    if (!pose)
        return std::nullopt;
    // Canvas cameras have only planar rotation; their inverse maps to the same Y-down space.
    const auto z = column(*pose, 2);
    if (std::abs(z.x) > epsilon || std::abs(z.y) > epsilon || z.z <= 0)
        return std::nullopt;
    const float parallax = p.parallax_reference_distance / (p.parallax_reference_distance + zpos);
    const float zoom = p.zoom * (zzoom ? 1 : parallax);
    const auto pan = scaled(column(*pose, 3), parallax);
    const Vec3 center{p.reference_size.width / 2 + pan.x, p.reference_size.height / 2 + pan.y, 0};
    const auto x = column(*pose, 0), y = column(*pose, 1);
    float sx = zoom * viewport.width / p.reference_size.width;
    float sy = zoom * viewport.height / p.reference_size.height;
    if (p.workspace_uniform_scale)
        sx = sy = std::min(sx, sy);
    auto view = basis({sx * x.x, sy * y.x, 0}, {sx * x.y, sy * y.y, 0}, {0, 0, 1}, {});
    const auto offset =
        subtract({viewport.x + viewport.width / 2, viewport.y + viewport.height / 2, 0},
                 transform_vector(view, center));
    view[12] = offset.x;
    view[13] = offset.y;
    return inverse_affine(view) ? std::optional{view} : std::nullopt;
}

std::optional<Mat4> billboard_matrix(const Mat4& world, Billboard mode, const Mat4& camera_world,
                                     const CameraProjection& projection, Vec3 pivot)
{
    if (!inverse_affine(world))
        return std::nullopt;
    if (mode == Billboard::None)
        return world;
    const auto pose = camera_pose(camera_world);
    if (!pose || !valid_projection(projection) || std::holds_alternative<Canvas2D>(projection) ||
        !finite(pivot))
        return std::nullopt;
    const auto position = transform_point(world, pivot);
    auto facing = std::holds_alternative<Orthographic3D>(projection)
                      ? column(*pose, 2)
                      : subtract(column(*pose, 3), position);
    if (mode == Billboard::YAxis) {
        facing.y = 0;
        // Looking straight down the locked axis leaves yaw unconstrained.
        // Preserve the authored heading when possible instead of rejecting
        // the entire output. The camera-right fallback also handles a tilted
        // authored basis whose forward axis is vertical.
        if (!unit(facing)) {
            facing = column(world, 2);
            facing.y = 0;
            if (!unit(facing)) {
                facing = cross(column(*pose, 0), Vec3{0, 1, 0});
                if (!unit(facing))
                    facing = {0, 0, 1};
            }
        }
    }
    const auto z = unit(facing);
    if (!z)
        return std::nullopt;
    const auto x = unit(cross(mode == Billboard::YAxis ? Vec3{0, 1, 0} : column(*pose, 1), *z));
    if (!x)
        return std::nullopt;
    const auto old_x = column(world, 0), old_y = column(world, 1), old_z = column(world, 2);
    const float sign = dot(old_x, cross(old_y, old_z)) < 0 ? -1.f : 1.f;
    auto result = basis(scaled(*x, sign * std::sqrt(dot(old_x, old_x))),
                        scaled(cross(*z, *x), std::sqrt(dot(old_y, old_y))),
                        scaled(*z, std::sqrt(dot(old_z, old_z))), {});
    const auto offset = subtract(position, transform_vector(result, pivot));
    result[12] = offset.x;
    result[13] = offset.y;
    result[14] = offset.z;
    return inverse_affine(result) ? std::optional{result} : std::nullopt;
}

std::optional<SpatialIntersection> intersect_rectangle(const SpatialRay& ray, const Mat4& world,
                                                       Rect bounds)
{
    const auto inverse = inverse_affine(world);
    if (!inverse || !valid_ray(ray) || !std::isfinite(bounds.width) ||
        !std::isfinite(bounds.height) || bounds.width <= 0 || bounds.height <= 0)
        return std::nullopt;
    const auto origin = transform_point(*inverse, ray.origin);
    const auto direction = transform_vector(*inverse, ray.direction);
    if (!finite(origin) || !finite(direction) ||
        std::abs(direction.z) <= epsilon * std::sqrt(dot(direction, direction)))
        return std::nullopt;
    const float t = -origin.z / direction.z;
    const auto point = add(origin, scaled(direction, t));
    if (!bounds.contains({point.x, point.y}))
        return std::nullopt;
    return intersection(
        ray, *inverse, t, {0, 0, 1},
        Vec2{(point.x - bounds.x) / bounds.width, 1 - (point.y - bounds.y) / bounds.height});
}

std::optional<SpatialIntersection> intersect_box(const SpatialRay& ray, const Mat4& world,
                                                 Vec3 minimum, Vec3 maximum)
{
    const auto inverse = inverse_affine(world);
    if (!inverse || !valid_ray(ray) || !finite(minimum) || !finite(maximum) ||
        minimum.x >= maximum.x || minimum.y >= maximum.y || minimum.z >= maximum.z)
        return std::nullopt;
    const auto origin = transform_point(*inverse, ray.origin);
    const auto direction = transform_vector(*inverse, ray.direction);
    if (!finite(origin) || !finite(direction))
        return std::nullopt;
    const float o[]{origin.x, origin.y, origin.z}, d[]{direction.x, direction.y, direction.z};
    const float lo[]{minimum.x, minimum.y, minimum.z}, hi[]{maximum.x, maximum.y, maximum.z};
    float enter = -std::numeric_limits<float>::infinity(), exit = -enter;
    int enter_axis = 0, exit_axis = 0;
    for (int i = 0; i < 3; ++i) {
        if (d[i] == 0) {
            if (o[i] < lo[i] || o[i] > hi[i])
                return std::nullopt;
            continue;
        }
        float a = (lo[i] - o[i]) / d[i], b = (hi[i] - o[i]) / d[i];
        if (a > b)
            std::swap(a, b);
        if (a > enter) {
            enter = a;
            enter_axis = i;
        }
        if (b < exit) {
            exit = b;
            exit_axis = i;
        }
        if (enter > exit)
            return std::nullopt;
    }
    const bool entering = enter >= ray.minimum_distance;
    const int axis = entering ? enter_axis : exit_axis;
    float normal[3]{};
    normal[axis] = (d[axis] > 0 ? -1.f : 1.f) * (entering ? 1.f : -1.f);
    return intersection(ray, *inverse, entering ? enter : exit, {normal[0], normal[1], normal[2]},
                        std::nullopt);
}

} // namespace noveltea::core
