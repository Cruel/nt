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

std::vector<CanvasOutline> canvas_centered_outline(const CanvasOutline& outline, float width,
                                                   Rect clip)
{
    if (!std::isfinite(width) || width <= 0 || clip.width <= 0 || clip.height <= 0)
        return {};
    const float half = width * .5f;
    // Work in projected coordinates, including mirrored, rotated and sheared
    // rectangles. Winding determines which side of each edge is exterior.
    const auto cross = [](Vec2 a, Vec2 b, Vec2 c) {
        return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    };
    const float area =
        cross(outline[0], outline[1], outline[2]) + cross(outline[0], outline[2], outline[3]);
    if (!std::isfinite(area) || std::abs(area) < 1e-6f)
        return {};
    const float winding = area > 0 ? 1.f : -1.f;
    std::array<Vec2, 4> normals{};
    for (std::size_t i = 0; i < 4; ++i) {
        const auto a = outline[i], b = outline[(i + 1) % 4];
        const float dx = b.x - a.x, dy = b.y - a.y;
        const float length = std::hypot(dx, dy);
        if (!std::isfinite(length) || length < 1e-6f)
            return {};
        normals[i] = {winding * dy / length, -winding * dx / length};
    }

    std::vector<CanvasOutline> result;
    // Clip a convex polygon against a half-plane. The same operation also
    // partitions the interior stroke without overlapping translucent strips.
    const auto clip_polygon = [](const std::vector<Vec2>& polygon, const auto& distance) {
        std::vector<Vec2> next;
        if (polygon.empty())
            return next;
        auto previous = polygon.back();
        float previous_distance = distance(previous);
        for (const auto point : polygon) {
            const float d = distance(point);
            if ((d >= 0) != (previous_distance >= 0)) {
                const float t = previous_distance / (previous_distance - d);
                next.push_back({previous.x + (point.x - previous.x) * t,
                                previous.y + (point.y - previous.y) * t});
            }
            if (d >= 0)
                next.push_back(point);
            previous = point;
            previous_distance = d;
        }
        return next;
    };
    // Clip the actual filled stroke, not its centerline, to the output.
    const auto emit = [&](std::vector<Vec2> polygon) {
        for (int side = 0; side < 4 && !polygon.empty(); ++side) {
            polygon = clip_polygon(polygon, [&](Vec2 p) {
                switch (side) {
                case 0:
                    return p.x - clip.x;
                case 1:
                    return clip.x + clip.width - p.x;
                case 2:
                    return p.y - clip.y;
                default:
                    return clip.y + clip.height - p.y;
                }
            });
        }
        if (polygon.size() == 4)
            result.push_back({polygon[0], polygon[1], polygon[2], polygon[3]});
        else
            for (std::size_t i = 1; i + 1 < polygon.size(); ++i)
                result.push_back({polygon[0], polygon[i], polygon[i + 1], polygon[i + 1]});
    };
    std::array<Vec2, 4> incoming{}, outgoing{};
    for (std::size_t i = 0; i < 4; ++i) {
        const auto p = outline[i], a = normals[(i + 3) % 4], b = normals[i];
        const float denom = 1 + a.x * b.x + a.y * b.y;
        if (denom >= .125f) {
            // Mitered corner, bounded to four half-widths.
            incoming[i] =
                outgoing[i] = {p.x + half * (a.x + b.x) / denom, p.y + half * (a.y + b.y) / denom};
        } else {
            // Bevel nearly singular corners instead of creating huge spikes.
            incoming[i] = {p.x + half * a.x, p.y + half * a.y};
            outgoing[i] = {p.x + half * b.x, p.y + half * b.y};
            emit({p, incoming[i], outgoing[i], outgoing[i]});
        }
    }
    for (std::size_t i = 0; i < 4; ++i) {
        const auto j = (i + 1) % 4;
        emit({outline[i], outline[j], incoming[j], outgoing[i]});
    }
    // Erode the original quad by half the stroke width. Emit the portion
    // removed at each edge before continuing with the remaining polygon.
    // Even if a tiny or highly sheared rectangle has no surviving interior,
    // this fills it exactly once instead of crossing or inverting a miter.
    std::vector<Vec2> interior(outline.begin(), outline.end());
    for (std::size_t i = 0; i < 4 && !interior.empty(); ++i) {
        const auto p = outline[i], n = normals[i];
        const auto distance = [&](Vec2 q) {
            return -half - ((q.x - p.x) * n.x + (q.y - p.y) * n.y);
        };
        emit(clip_polygon(interior, [&](Vec2 q) { return -distance(q); }));
        interior = clip_polygon(interior, distance);
    }
    return result;
}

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

std::optional<Rect> editable_canvas_bounds(const core::MountedStageNode& node)
{
    for (const auto& attachment : node.attachments)
        if (const auto* text = std::get_if<core::StageText>(&attachment))
            return text->bounds;
    return node.canvas_bounds;
}

std::optional<core::Mat4> canvas_resize_basis(const core::CanvasStageOutputFrame& output,
                                              const core::MountedStageNode& node)
{
    // Ownership is enforced by ViewportEditOverlay; the standalone
    // Composition preview uses an authored Composition occurrence.
    if (!editable_canvas_bounds(node))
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
