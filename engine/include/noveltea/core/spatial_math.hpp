#pragma once
#ifndef NOVELTEA_CORE_SPATIAL_MATH_HPP
#define NOVELTEA_CORE_SPATIAL_MATH_HPP

#include "noveltea/math/geometry.hpp"

#include <array>
#include <optional>
#include <string_view>
#include <variant>

namespace noveltea::core {

using Mat4 = std::array<float, 16>; // Column major, column vectors.
inline constexpr Mat4 identity_matrix{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

struct Quaternion {
    float x = 0, y = 0, z = 0, w = 1;
    bool operator==(const Quaternion&) const = default;
};

enum class Billboard {
    None,
    YAxis,
    Full
};

struct Transform {
    Vec3 position{};
    Quaternion rotation{};
    Vec3 scale{1, 1, 1};
    Vec3 pivot{};
    Billboard billboard = Billboard::None;
    bool operator==(const Transform&) const = default;
};

// Sparse layers replace only explicitly supplied fields.
struct TransformOverride {
    std::optional<Vec3> position;
    std::optional<Quaternion> rotation;
    std::optional<Vec3> scale;
    std::optional<Vec3> pivot;
    std::optional<Billboard> billboard;
    bool operator==(const TransformOverride&) const = default;
};

struct EvaluatedTransform {
    Transform local;
    Mat4 world;
};

[[nodiscard]] Quaternion euler_yxz_degrees(Vec3 degrees);
// The canonical inverse: X in [-90, 90], Y and Z in [-180, 180), never negative zero. At a pole Z
// is 0. Every target returns the same bits, because Lua sees the result and Replay repeats it. A
// zero or non-finite rotation returns zero angles.
[[nodiscard]] Vec3 canonical_euler_yxz_degrees(Quaternion rotation);
[[nodiscard]] Quaternion slerp(Quaternion a, Quaternion b, float fraction);
enum class AimFailure {
    InvalidInput,
    SingularParent,
    CoincidentTarget,
    InvalidUp,
    CollinearUp,
    Unsatisfied
};
struct AimSolution {
    Quaternion rotation{};
    std::optional<AimFailure> failure = std::nullopt;
};
// The diagnostic code that Scenes, resolve hooks and Stage Controllers report.
[[nodiscard]] const char* aim_failure_code(AimFailure failure);
// The parent-local rotation that points local -Z from the transformed pivot of `local` at a world
// point, with local +Y as close as possible to world `up`. `local` supplies the position and scale.
// Its rotation is ignored. A nonzero pivot moves the local origin, which is where a Camera looks
// from, off that line.
[[nodiscard]] AimSolution solve_aim(const Transform& local, const Mat4& parent, Vec3 world_target,
                                    Vec3 world_up);
[[nodiscard]] Mat4 multiply(const Mat4& a, const Mat4& b);
[[nodiscard]] Vec3 transform_point(const Mat4& matrix, Vec3 point);
[[nodiscard]] Vec3 transform_vector(const Mat4& matrix, Vec3 vector);
[[nodiscard]] std::optional<Mat4> inverse_affine(const Mat4& matrix);
[[nodiscard]] std::optional<Mat4> local_matrix(const Transform& transform);
[[nodiscard]] std::optional<EvaluatedTransform>
evaluate_transform(const Transform& authored, const TransformOverride& desired,
                   const TransformOverride& finite_operation, const TransformOverride& disposable,
                   const Mat4& parent = identity_matrix);
[[nodiscard]] std::optional<EvaluatedTransform>
evaluate_transform(const Transform& authored, const TransformOverride& desired,
                   const TransformOverride& motion_replace,
                   const TransformOverride& finite_operation,
                   const TransformOverride& motion_additive, const TransformOverride& disposable,
                   const Mat4& parent = identity_matrix);
[[nodiscard]] std::optional<EvaluatedTransform>
evaluate_transform(const Transform& authored, const TransformOverride& desired,
                   const TransformOverride& motion_replace,
                   const TransformOverride& finite_operation,
                   const TransformOverride& motion_additive, const TransformOverride& disposable,
                   const TransformOverride& controller, const Mat4& parent);

struct Canvas2D {
    // The owning node's XY position pans relative to the reference canvas center.
    Size reference_size{1920, 1080};
    float zoom = 1;
    float parallax_reference_distance = 1000;
    // Evaluated editor workspace lens only; never an authored camera field.
    bool workspace_uniform_scale = false;
    bool operator==(const Canvas2D&) const = default;
};
struct Orthographic3D {
    float vertical_size = 10;
    float near_clip = 0.1f;
    float far_clip = 1000;
    // Evaluated editor workspace lens only; never an authored camera field.
    bool workspace_depth = false;
    bool operator==(const Orthographic3D&) const = default;
};
struct Perspective3D {
    float vertical_fov_degrees = 60;
    float near_clip = 0.1f;
    float far_clip = 1000;
    bool operator==(const Perspective3D&) const = default;
};
using CameraProjection = std::variant<Canvas2D, Orthographic3D, Perspective3D>;

// The one native lens parameter of each projection.
enum class CameraLensKind {
    Zoom,        // Canvas2D
    FovDeg,      // Perspective3D, vertical
    VerticalSize // Orthographic3D
};
struct CameraLens {
    CameraLensKind kind = CameraLensKind::Zoom;
    float value = 1;
    bool operator==(const CameraLens&) const = default;
};
// `zoom`, `fovDeg` or `verticalSize`, as in documents and saves.
[[nodiscard]] std::string_view camera_lens_name(CameraLensKind kind) noexcept;
[[nodiscard]] std::optional<CameraLensKind> camera_lens_kind(std::string_view name) noexcept;
[[nodiscard]] bool valid_camera_lens(const CameraLens& lens) noexcept;
[[nodiscard]] CameraLens camera_lens(const CameraProjection& projection) noexcept;
// Returns false and changes nothing when the projection has another lens parameter.
bool set_camera_lens(CameraProjection& projection, const CameraLens& lens) noexcept;

// Camera pose is the same orthonormal world basis used by the view matrices,
// independent of the scale of its authored ancestors.
[[nodiscard]] std::optional<Transform> camera_world_pose(const Mat4& world);
[[nodiscard]] std::optional<CameraProjection>
interpolate_camera_projection(const CameraProjection& source, const CameraProjection& target,
                              float progress);

struct SpatialRay {
    Vec3 origin;
    Vec3 direction; // Unit world vector.
    float minimum_distance;
    float maximum_distance;
};

[[nodiscard]] bool valid_projection(const CameraProjection& projection);
struct CameraMatrices {
    Mat4 view;
    Mat4 projection; // Right-handed canonical clip depth [-1, 1].
};
enum class ClipDepthRange {
    NegativeOneToOne,
    ZeroToOne
};
// Remap only clip Z; preserve X, Y and W so picking stays backend-neutral.
[[nodiscard]] Mat4 projection_for_clip_depth(const Mat4& canonical, ClipDepthRange range);
[[nodiscard]] std::optional<CameraMatrices>
camera_matrices(const CameraProjection& projection, const Mat4& camera_world, Rect viewport);
// Viewport coordinates are top-left, Y-down. A 3D camera looks along local -Z.
[[nodiscard]] std::optional<SpatialRay> camera_ray(const CameraProjection& projection,
                                                   const Mat4& camera_world, Rect viewport,
                                                   Vec2 pointer);
[[nodiscard]] std::optional<Vec2> canvas_point(const Canvas2D& projection, const Mat4& camera_world,
                                               Rect viewport, Vec2 pointer, float zpos, bool zzoom);
[[nodiscard]] std::optional<Mat4> canvas_view_matrix(const Canvas2D& projection,
                                                     const Mat4& camera_world, Rect viewport,
                                                     float zpos, bool zzoom);
[[nodiscard]] std::optional<Mat4> billboard_matrix(const Mat4& world, Billboard mode,
                                                   const Mat4& camera_world,
                                                   const CameraProjection& projection,
                                                   Vec3 pivot = {});

struct SpatialIntersection {
    Vec3 local_position;
    Vec3 world_position;
    float distance;
    std::optional<Vec2> uv;
    std::optional<Vec3> normal;
};

// Local rectangle lies in XY at Z=0; bounds are local and support mirrored transforms.
[[nodiscard]] std::optional<SpatialIntersection>
intersect_rectangle(const SpatialRay& ray, const Mat4& world, Rect bounds);
[[nodiscard]] std::optional<SpatialIntersection>
intersect_box(const SpatialRay& ray, const Mat4& world, Vec3 minimum, Vec3 maximum);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_SPATIAL_MATH_HPP
