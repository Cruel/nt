#include "viewport_gizmo_3d.hpp"

#include <algorithm>
#include <cmath>

namespace noveltea::editor_preview {
namespace {

constexpr float tolerance = 1e-5f;
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Vec3 scaled(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
std::optional<Vec3> unit(Vec3 a)
{
    const auto length = std::sqrt(dot(a, a));
    if (!std::isfinite(length) || length <= 0)
        return std::nullopt;
    return scaled(a, 1 / length);
}
constexpr std::array<Vec3, 3> basis{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
constexpr std::array axes{EditAxis::X, EditAxis::Y, EditAxis::Z};
std::size_t axis_index(EditAxis axis)
{
    return axis == EditAxis::X ? 0 : axis == EditAxis::Y ? 1 : 2;
}
bool similarity(const core::Mat4& m)
{
    const auto x = core::transform_vector(m, basis[0]);
    const auto y = core::transform_vector(m, basis[1]);
    const auto z = core::transform_vector(m, basis[2]);
    const auto length = dot(x, x);
    return std::isfinite(length) && length > 0 &&
           std::abs(dot(y, y) - length) <= tolerance * length &&
           std::abs(dot(z, z) - length) <= tolerance * length &&
           std::abs(dot(x, y)) <= tolerance * length && std::abs(dot(x, z)) <= tolerance * length &&
           std::abs(dot(y, z)) <= tolerance * length;
}
std::optional<std::array<std::size_t, 3>> signed_permutation(const core::Mat4& m)
{
    std::array<std::size_t, 3> world_to_local{};
    std::array<bool, 3> seen{};
    for (std::size_t i = 0; i < 3; ++i) {
        const auto column = unit(core::transform_vector(m, basis[i]));
        if (!column)
            return std::nullopt;
        std::size_t j = 0;
        for (; j < 3; ++j)
            if (std::abs(dot(*column, basis[j])) >= 1 - tolerance &&
                std::sqrt(dot(cross(*column, basis[j]), cross(*column, basis[j]))) <= tolerance)
                break;
        if (j == 3 || seen[j])
            return std::nullopt;
        seen[j] = true;
        world_to_local[j] = i;
    }
    return world_to_local;
}
} // namespace

std::optional<WorldGestureFrame>
world_gesture_frame(const core::Mat4& parent, const core::Transform& local, EditOperation operation)
{
    const auto inverse = core::inverse_affine(parent);
    if (!inverse)
        return std::nullopt;
    const auto rotation = core::local_matrix(core::Transform{.rotation = local.rotation});
    if (!rotation)
        return std::nullopt;
    const auto authored_frame = core::multiply(parent, *rotation);
    const auto axis = basis[axis_index(operation.axis)];
    WorldGestureFrame result{operation, false, axis, axis, operation.axis};
    if (operation.orientation == EditOrientation::World) {
        bool eligible = true;
        if (operation.tool == EditTool::Rotate)
            eligible = similarity(parent);
        else if (operation.tool == EditTool::Scale && operation.axis != EditAxis::Free) {
            const auto permutation =
                similarity(parent) ? signed_permutation(authored_frame) : std::nullopt;
            eligible = permutation.has_value();
            if (permutation)
                result.local_scale_axis = axes[(*permutation)[axis_index(operation.axis)]];
        }
        if (!eligible) {
            result.local_fallback = true;
            result.operation.orientation = EditOrientation::Local;
        }
    }
    if (result.operation.orientation == EditOrientation::Local) {
        const auto direction = unit(core::transform_vector(authored_frame, axis));
        if (!direction)
            return std::nullopt;
        result.world_axis = *direction;
    } else if (operation.tool == EditTool::Rotate) {
        const auto direction = unit(core::transform_vector(*inverse, axis));
        if (!direction)
            return std::nullopt;
        // Rotation axes are axial vectors: conjugation by a reflection
        // reverses the handedness, without altering authored signed scales.
        const auto determinant = dot(core::transform_vector(parent, basis[0]),
                                     cross(core::transform_vector(parent, basis[1]),
                                           core::transform_vector(parent, basis[2])));
        result.local_rotation_axis = scaled(*direction, determinant < 0 ? -1.f : 1.f);
    }
    return result;
}

} // namespace noveltea::editor_preview
