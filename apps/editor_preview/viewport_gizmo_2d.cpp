#include "viewport_gizmo_2d.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace noveltea::editor_preview {
namespace {
Vec2 midpoint(Vec2 a, Vec2 b) { return {(a.x + b.x) / 2, (a.y + b.y) / 2}; }
const char* resize_cursor(Vec2 a, Vec2 b)
{
    const auto dx = a.x - b.x, dy = a.y - b.y;
    // Quantize orientation to the nearest of the four CSS resize axes.
    constexpr float tangent = .41421356f;
    if (std::abs(dy) <= tangent * std::abs(dx))
        return "ew-resize";
    if (std::abs(dx) <= tangent * std::abs(dy))
        return "ns-resize";
    return dx * dy >= 0 ? "nwse-resize" : "nesw-resize";
}
} // namespace

std::array<CanvasHandle, 8> canvas_resize_handles(const CanvasOutline& outline)
{
    const auto direction = [](Vec2 a, Vec2 b) {
        const auto length = std::hypot(b.x - a.x, b.y - a.y);
        return length > 1e-6f ? Vec2{(b.x - a.x) / length, (b.y - a.y) / length} : Vec2{};
    };
    const auto x = direction(outline[0], outline[1]);
    const auto y = direction(outline[0], outline[3]);
    const std::array<Vec2, 8> directions{{{-x.x - y.x, -x.y - y.y},
                                          {-y.x, -y.y},
                                          {x.x - y.x, x.y - y.y},
                                          x,
                                          {x.x + y.x, x.y + y.y},
                                          y,
                                          {y.x - x.x, y.y - x.y},
                                          {-x.x, -x.y}}};
    const std::array corners{
        BoundsCorner::NorthWest, BoundsCorner::North, BoundsCorner::NorthEast, BoundsCorner::East,
        BoundsCorner::SouthEast, BoundsCorner::South, BoundsCorner::SouthWest, BoundsCorner::West};
    std::array<CanvasHandle, 8> result{};
    for (std::size_t i = 0; i < result.size(); ++i) {
        const auto p = i % 2 ? midpoint(outline[i / 2], outline[(i / 2 + 1) % 4]) : outline[i / 2];
        result[i] = {corners[i], p, resize_cursor(directions[i], {})};
    }
    return result;
}

std::optional<CanvasHandle> hit_canvas_resize(const CanvasOutline& outline, Vec2 point,
                                              float radius)
{
    std::optional<CanvasHandle> hit;
    for (const auto handle : canvas_resize_handles(outline)) {
        const auto distance = std::hypot(point.x - handle.point.x, point.y - handle.point.y);
        if (distance < radius) {
            radius = distance;
            hit = handle;
        }
    }
    return hit;
}

std::array<Vec2, 4> canvas_rotation_handles(const CanvasOutline& outline, float offset)
{
    const auto center = midpoint(outline[0], outline[2]);
    auto result = outline;
    for (auto& point : result) {
        const auto dx = point.x - center.x, dy = point.y - center.y;
        const auto length = std::hypot(dx, dy);
        if (length > 1e-6f) {
            point.x += offset * dx / length;
            point.y += offset * dy / length;
        }
    }
    return result;
}

bool hit_canvas_rotation(const CanvasOutline& outline, Vec2 point, float radius, float offset)
{
    for (const auto handle : canvas_rotation_handles(outline, offset))
        if (std::hypot(point.x - handle.x, point.y - handle.y) < radius)
            return true;
    return false;
}

std::optional<core::Mat4> canvas_resize_basis(const core::CanvasStageOutputFrame& output,
                                              const core::MountedStageNode& node)
{
    // Ownership is enforced by ViewportEditOverlay; the standalone
    // Composition preview uses an authored Composition occurrence.
    if (!node.canvas_bounds)
        return std::nullopt;
    const auto pose = std::ranges::find_if(output.evaluated_nodes, [&](const auto& evaluated) {
        return evaluated.occurrence == node.occurrence;
    });
    const auto view =
        core::canvas_view_matrix(output.projection, output.camera_world, output.viewport,
                                 node.canvas.zpos, node.canvas.zzoom);
    if (!view || pose == output.evaluated_nodes.end())
        return std::nullopt;
    return core::inverse_affine(core::multiply(*view, pose->transform.world));
}

std::optional<Rect> resize_canvas_rect(Rect original, BoundsCorner corner, Vec2 delta,
                                       bool normalized, CanvasModifiers modifiers)
{
    const float right = original.x + original.width, bottom = original.y + original.height;
    if (!std::isfinite(original.x) || !std::isfinite(original.y) || !std::isfinite(right) ||
        !std::isfinite(bottom) || !std::isfinite(delta.x) || !std::isfinite(delta.y) ||
        original.width <= 0 || original.height <= 0 ||
        (normalized && (original.x < 0 || original.y < 0 || right > 1 || bottom > 1)))
        return std::nullopt;
    if (delta.x == 0 && delta.y == 0)
        return original;
    const float minimum = normalized ? 0.0001f : 0.001f;
    const float min_width = std::min(original.width, minimum);
    const float min_height = std::min(original.height, minimum);
    const int x = corner == BoundsCorner::NorthWest || corner == BoundsCorner::SouthWest ||
                          corner == BoundsCorner::West
                      ? -1
                  : corner == BoundsCorner::NorthEast || corner == BoundsCorner::SouthEast ||
                          corner == BoundsCorner::East
                      ? 1
                      : 0;
    const int y = corner == BoundsCorner::NorthWest || corner == BoundsCorner::NorthEast ||
                          corner == BoundsCorner::North
                      ? -1
                  : corner == BoundsCorner::SouthWest || corner == BoundsCorner::SouthEast ||
                          corner == BoundsCorner::South
                      ? 1
                      : 0;
    const auto max_extent = [&](float start, float extent, int direction) {
        if (!normalized)
            return std::numeric_limits<float>::infinity();
        if (modifiers.alt) {
            const auto center = start + extent / 2;
            return 2 * std::min(center, 1 - center);
        }
        return direction < 0 ? start + extent : 1 - start;
    };
    const float multiplier = modifiers.alt ? 2 : 1;
    float width = original.width + multiplier * x * delta.x;
    float height = original.height + multiplier * y * delta.y;
    // The original rectangle is admissible; retain it as a feasible upper
    // bound even when float rounding puts the symmetric center on an edge.
    const float max_width = std::max(original.width, max_extent(original.x, original.width, x));
    const float max_height = std::max(original.height, max_extent(original.y, original.height, y));
    if (modifiers.shift && x && y) {
        const auto sx = width / original.width, sy = height / original.height;
        const auto factor =
            std::clamp(std::abs(sx - 1) >= std::abs(sy - 1) ? sx : sy,
                       std::max(min_width / original.width, min_height / original.height),
                       std::min(max_width / original.width, max_height / original.height));
        width = original.width * factor;
        height = original.height * factor;
    } else {
        if (x)
            width = std::clamp(width, min_width, max_width);
        if (y)
            height = std::clamp(height, min_height, max_height);
    }
    auto left = original.x + (x == 0 ? 0
                                     : (original.width - width) * (modifiers.alt ? .5f
                                                                   : x < 0       ? 1.f
                                                                                 : 0.f));
    auto top = original.y + (y == 0 ? 0
                                    : (original.height - height) * (modifiers.alt ? .5f
                                                                    : y < 0       ? 1.f
                                                                                  : 0.f));
    if (normalized) {
        width = std::min(width, 1.f);
        height = std::min(height, 1.f);
        left = std::clamp(left, 0.f, 1.f - width);
        top = std::clamp(top, 0.f, 1.f - height);
    }
    if (!std::isfinite(left) || !std::isfinite(top) || !std::isfinite(width) ||
        !std::isfinite(height) || width <= 0 || height <= 0 || left + width <= left ||
        top + height <= top)
        return std::nullopt;
    return Rect{left, top, width, height};
}

std::optional<core::TransformOverride> canvas_pivot_sample(const core::Transform& original,
                                                           Vec3 parent_delta)
{
    const auto matrix = core::local_matrix(original);
    const auto inverse = matrix ? core::inverse_affine(*matrix) : std::nullopt;
    if (!inverse)
        return std::nullopt;
    const auto local = core::transform_vector(*inverse, parent_delta);
    const auto compensation = core::transform_vector(*matrix, local);
    const Vec3 pivot{original.pivot.x + local.x, original.pivot.y + local.y,
                     original.pivot.z + local.z};
    const Vec3 position{original.position.x + compensation.x, original.position.y + compensation.y,
                        original.position.z + compensation.z};
    const auto finite = [](Vec3 v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };
    if (!finite(pivot) || !finite(position))
        return std::nullopt;
    return core::TransformOverride{.position = position, .pivot = pivot};
}
} // namespace noveltea::editor_preview
