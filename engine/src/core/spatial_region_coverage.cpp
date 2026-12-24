#include "noveltea/core/spatial_region_coverage.hpp"
#include "spatial_region_coverage_internal.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numeric>
#include <tuple>
#include <type_traits>

namespace noveltea::core {
namespace region_coverage_detail {

bool valid_rectangle(Rect rect)
{
    return std::isfinite(rect.x) && std::isfinite(rect.y) && std::isfinite(rect.width) &&
           std::isfinite(rect.height) && rect.width > 0 && rect.height > 0;
}

bool valid_source_uv(Rect uv)
{
    return valid_rectangle(uv) && uv.x >= 0 && uv.y >= 0 && uv.x + uv.width <= 1.000001f &&
           uv.y + uv.height <= 1.000001f;
}

} // namespace region_coverage_detail

namespace {

using region_coverage_detail::valid_rectangle;
using region_coverage_detail::valid_source_uv;

Vec2 remap_uv(Rect uv, Vec2 point)
{
    return {uv.x + uv.width * point.x, uv.y + uv.height * point.y};
}

double orientation(Vec2 a, Vec2 b, Vec2 p)
{
    return (static_cast<double>(b.x) - a.x) * (static_cast<double>(p.y) - a.y) -
           (static_cast<double>(b.y) - a.y) * (static_cast<double>(p.x) - a.x);
}

bool on_segment(Vec2 a, Vec2 b, Vec2 p)
{
    return orientation(a, b, p) == 0 && p.x >= std::min(a.x, b.x) && p.x <= std::max(a.x, b.x) &&
           p.y >= std::min(a.y, b.y) && p.y <= std::max(a.y, b.y);
}

bool segments_intersect(Vec2 a, Vec2 b, Vec2 c, Vec2 d)
{
    const auto ab_c = orientation(a, b, c), ab_d = orientation(a, b, d);
    const auto cd_a = orientation(c, d, a), cd_b = orientation(c, d, b);
    return (((ab_c < 0 && ab_d > 0) || (ab_c > 0 && ab_d < 0)) &&
            ((cd_a < 0 && cd_b > 0) || (cd_a > 0 && cd_b < 0))) ||
           on_segment(a, b, c) || on_segment(a, b, d) || on_segment(c, d, a) || on_segment(c, d, b);
}

} // namespace

namespace region_coverage_detail {

bool valid_polygon(std::span<const Vec2> vertices)
{
    if (vertices.empty())
        return true;
    if (vertices.size() < 3 || vertices.size() > max_input_region_polygon_vertices)
        return false;
    double area = 0;
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        const auto a = vertices[i], b = vertices[(i + 1) % vertices.size()];
        const auto c = vertices[(i + 2) % vertices.size()];
        if (!(a.x >= 0 && a.x <= 1 && a.y >= 0 && a.y <= 1) || a == b || on_segment(a, b, c) ||
            on_segment(b, c, a))
            return false;
        area += orientation({}, a, b);
        for (std::size_t j = i + 2; j < vertices.size(); ++j) {
            if (i == 0 && j == vertices.size() - 1)
                continue;
            if (segments_intersect(a, b, vertices[j], vertices[(j + 1) % vertices.size()]))
                return false;
        }
    }
    return area != 0;
}

bool polygon_contains(std::span<const Vec2> vertices, Vec2 uv)
{
    if (vertices.empty())
        return true;
    bool inside = false;
    for (std::size_t i = 0, j = vertices.size() - 1; i < vertices.size(); j = i++) {
        const auto a = vertices[j], b = vertices[i];
        if (on_segment(a, b, uv))
            return true;
        if ((a.y > uv.y) != (b.y > uv.y) &&
            uv.x < a.x + (static_cast<double>(b.x) - a.x) * (uv.y - a.y) / (b.y - a.y))
            inside = !inside;
    }
    return inside;
}

bool invertible_canvas_projection(const Mat4& world)
{
    const float determinant = world[0] * world[5] - world[1] * world[4];
    const float scale = std::hypot(world[0], world[1]) * std::hypot(world[4], world[5]);
    return std::isfinite(determinant) && std::isfinite(scale) && scale > 0 &&
           std::abs(determinant) > 1e-6f * scale;
}

} // namespace region_coverage_detail

namespace {
using region_coverage_detail::invertible_canvas_projection;
using region_coverage_detail::polygon_contains;
using region_coverage_detail::valid_polygon;

std::int32_t cross_owner_priority(const InputRegion& region)
{
    return region.legacy_owner_order ? 0 : region.input_order;
}

bool alpha_admits(const InputRegion& region, std::optional<float> alpha)
{
    return region.admits_input &&
           ((!region.alpha_mask && !region.sample_visual_alpha) ||
            (alpha && std::isfinite(*alpha) && *alpha >= region.alpha_threshold && *alpha <= 1));
}

} // namespace

namespace region_coverage_detail {

bool valid_region(const InputRegion& region)
{
    const auto finite = [](Vec3 v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };
    if ((region.mask_mode != InputMaskMode::Alpha &&
         region.mask_mode != InputMaskMode::AlphaOrLuminance &&
         region.mask_mode != InputMaskMode::Indexed) ||
        // V1 visual-alpha lowering also retains its source Image reference.
        // The additive highlighted contract must identify only one mask.
        (region.has_highlight() && region.alpha_mask && region.sample_visual_alpha) ||
        (region.uses_explicit_mask_coverage() &&
         (!region.alpha_mask || region.sample_visual_alpha)) ||
        (region.mask_mode == InputMaskMode::Indexed
             ? (!region.mask_index || *region.mask_index == 0)
             : region.mask_index.has_value()) ||
        !(region.alpha_threshold >= 0 && region.alpha_threshold <= 1) ||
        !valid_source_uv(region.source_uv) || !valid_source_uv(region.polygon_uv) ||
        !(region.hit_tolerance_px >= 0 &&
          region.hit_tolerance_px <= max_input_region_hit_tolerance_px))
        return false;
    if (const auto* rect = std::get_if<Rect>(&region.shape))
        return valid_rectangle(*rect) && valid_polygon(region.polygon);
    const auto& box = std::get<InputBox>(region.shape);
    return region.polygon.empty() && region.hit_tolerance_px == 0 && !region.alpha_mask &&
           !region.sample_visual_alpha && finite(box.minimum) && finite(box.maximum) &&
           box.minimum.x < box.maximum.x && box.minimum.y < box.maximum.y &&
           box.minimum.z < box.maximum.z;
}

bool aligned_region_bounds(const InputRegion& region, Rect owner, Rect uv, bool world_plane)
{
    const auto* bounds = std::get_if<Rect>(&region.shape);
    if (!bounds)
        return false;
    // A sub-envelope may occupy any portion of the owner raster, provided
    // its local geometry and source UVs describe the same texels.
    const auto& source = region.source_uv;
    const auto near = [](float a, float b) {
        return std::abs(a - b) <= 8 * std::numeric_limits<float>::epsilon() *
                                      std::max({1.f, std::abs(a), std::abs(b)});
    };
    if (!valid_source_uv(uv) || !valid_source_uv(source) || source.x < uv.x || source.y < uv.y ||
        (!near(source.x + source.width, uv.x + uv.width) &&
         source.x + source.width > uv.x + uv.width) ||
        (!near(source.y + source.height, uv.y + uv.height) &&
         source.y + source.height > uv.y + uv.height))
        return false;
    const float x = (source.x - uv.x) / uv.width;
    const float y = (source.y - uv.y) / uv.height;
    const float width = source.width / uv.width;
    const float height = source.height / uv.height;
    return near(bounds->x, owner.x + x * owner.width) &&
           near(bounds->y, owner.y + (world_plane ? 1 - y - height : y) * owner.height) &&
           near(bounds->width, width * owner.width) && near(bounds->height, height * owner.height);
}

} // namespace region_coverage_detail

namespace {
using region_coverage_detail::aligned_region_bounds;
using region_coverage_detail::valid_region;
} // namespace

std::optional<std::vector<std::array<Vec2, 3>>>
input_region_highlight_triangles(const InputRegion& region)
{
    if (!std::holds_alternative<Rect>(region.shape) || !valid_polygon(region.polygon) ||
        !valid_source_uv(region.polygon_uv))
        return std::nullopt;
    std::vector<Vec2> vertices = region.polygon;
    if (vertices.empty())
        vertices = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    double area = 0;
    for (std::size_t i = 0; i < vertices.size(); ++i)
        area += orientation({}, vertices[i], vertices[(i + 1) % vertices.size()]);
    const double winding = area > 0 ? 1 : -1;
    const auto crop = region.polygon_uv;
    std::vector<std::array<Vec2, 3>> result;
    const auto append = [&](Vec2 a, Vec2 b, Vec2 c) {
        // Clip each convex triangle independently; disconnected intersections
        // of a concave authored polygon cannot introduce a bridging edge.
        std::vector<Vec2> clipped{a, b, c};
        for (int edge = 0; edge < 4 && !clipped.empty(); ++edge) {
            const auto distance = [&](Vec2 p) -> double {
                switch (edge) {
                case 0:
                    return double{p.x} - crop.x;
                case 1:
                    return double{crop.x} + crop.width - p.x;
                case 2:
                    return double{p.y} - crop.y;
                default:
                    return double{crop.y} + crop.height - p.y;
                }
            };
            std::vector<Vec2> next;
            for (std::size_t i = 0; i < clipped.size(); ++i) {
                const auto from = clipped[i], to = clipped[(i + 1) % clipped.size()];
                const auto d0 = distance(from), d1 = distance(to);
                if (d0 >= 0)
                    next.push_back(from);
                if ((d0 < 0 && d1 > 0) || (d0 > 0 && d1 < 0)) {
                    const auto t = d0 / (d0 - d1);
                    next.push_back(
                        {static_cast<float>(std::lerp(double{from.x}, double{to.x}, t)),
                         static_cast<float>(std::lerp(double{from.y}, double{to.y}, t))});
                }
            }
            clipped = std::move(next);
        }
        for (auto& point : clipped)
            point = {std::clamp((point.x - crop.x) / crop.width, 0.f, 1.f),
                     std::clamp((point.y - crop.y) / crop.height, 0.f, 1.f)};
        for (std::size_t i = 2; i < clipped.size(); ++i)
            if (orientation(clipped[0], clipped[i - 1], clipped[i]) != 0)
                result.push_back({clipped[0], clipped[i - 1], clipped[i]});
    };
    while (vertices.size() > 3) {
        bool removed = false;
        for (std::size_t i = 0; i < vertices.size(); ++i) {
            const auto before = (i + vertices.size() - 1) % vertices.size();
            const auto after = (i + 1) % vertices.size();
            const auto a = vertices[before], b = vertices[i], c = vertices[after];
            const auto turn = orientation(a, b, c) * winding;
            if (turn < 0)
                continue;
            if (turn > 0) {
                bool occupied = false;
                for (std::size_t j = 0; j < vertices.size(); ++j) {
                    if (j == before || j == i || j == after)
                        continue;
                    const auto p = vertices[j];
                    if (orientation(a, b, p) * winding >= 0 &&
                        orientation(b, c, p) * winding >= 0 &&
                        orientation(c, a, p) * winding >= 0) {
                        occupied = true;
                        break;
                    }
                }
                if (occupied)
                    continue;
                append(a, b, c);
            }
            vertices.erase(vertices.begin() + i);
            removed = true;
            break;
        }
        if (!removed)
            return std::nullopt;
    }
    append(vertices[0], vertices[1], vertices[2]);
    return result;
}

std::optional<compiled::Visual> input_region_highlight_source(const StageAttachment& attachment)
{
    if (const auto* visual = std::get_if<Visual>(&attachment))
        return visual->source;
    if (const auto* mesh = std::get_if<Mesh>(&attachment);
        mesh && mesh->primitive == MeshPrimitive::Plane && mesh->texture)
        return compiled::ImageVisual{*mesh->texture};
    return std::nullopt;
}

std::optional<std::size_t>
input_region_highlight_owner(const InputRegion& region,
                             std::span<const StageAttachment> attachments)
{
    std::optional<std::size_t> result;
    std::size_t raster_owners = 0;
    for (std::size_t i = 0; i < attachments.size(); ++i) {
        if (input_region_highlight_source(attachments[i]) ||
            (std::holds_alternative<Mesh>(attachments[i]) &&
             std::get<Mesh>(attachments[i]).primitive == MeshPrimitive::Box &&
             std::get<Mesh>(attachments[i]).texture))
            ++raster_owners;
        bool aligned = false;
        if (const auto* visual = std::get_if<Visual>(&attachments[i]))
            aligned = visual->source &&
                      (aligned_region_bounds(region, visual->bounds, visual->source_uv, false) ||
                       aligned_region_bounds(region, visual->bounds, visual->source_uv, true)) &&
                      visual->tracks.empty() && visual->scroll_per_second == Vec2{};
        else if (const auto* mesh = std::get_if<Mesh>(&attachments[i]))
            aligned =
                mesh->primitive == MeshPrimitive::Plane && mesh->texture &&
                aligned_region_bounds(
                    region, Rect{-mesh->size.x / 2, -mesh->size.y / 2, mesh->size.x, mesh->size.y},
                    {0, 0, 1, 1}, true);
        if (!aligned)
            continue;
        if (result)
            return std::nullopt;
        result = i;
    }
    return region.sample_visual_alpha && raster_owners != 1 ? std::nullopt : result;
}

std::optional<SpatialHitResult> pick_input_region(StageOccurrenceId node, const InputRegion& region,
                                                  const SpatialRay& ray, const Mat4& world,
                                                  std::optional<float> sampled_alpha)
{
    if (!valid_region(region) || !alpha_admits(region, sampled_alpha))
        return std::nullopt;
    const auto hit = std::visit(
        [&](const auto& shape) {
            using T = std::decay_t<decltype(shape)>;
            if constexpr (std::is_same_v<T, Rect>)
                return intersect_rectangle(ray, world, shape);
            else
                return intersect_box(ray, world, shape.minimum, shape.maximum);
        },
        region.shape);
    if (!hit)
        return std::nullopt;
    if (hit->uv &&
        ((!region.include_max_x && hit->uv->x >= 1) || (!region.include_max_y && hit->uv->y >= 1) ||
         !polygon_contains(region.polygon, remap_uv(region.polygon_uv, *hit->uv))))
        return std::nullopt;
    return SpatialHitResult{node,
                            region.id,
                            hit->local_position,
                            hit->world_position,
                            hit->distance,
                            hit->uv ? std::optional{remap_uv(region.source_uv, *hit->uv)}
                                    : std::nullopt,
                            hit->normal};
}

std::optional<SpatialHitResult> pick_canvas_region(StageOccurrenceId node,
                                                   const InputRegion& region, Vec2 stage_point,
                                                   const Mat4& world,
                                                   std::optional<float> sampled_alpha)
{
    const auto* rect = std::get_if<Rect>(&region.shape);
    const auto inverse = inverse_affine(world);
    if (!rect || !inverse || !valid_region(region) || !alpha_admits(region, sampled_alpha))
        return std::nullopt;
    // Solve the orthographic XY projection of the local rectangle, not a fictitious 3D distance.
    const float determinant = world[0] * world[5] - world[1] * world[4];
    if (!invertible_canvas_projection(world))
        return std::nullopt;
    const float x = stage_point.x - world[12], y = stage_point.y - world[13];
    const Vec3 local{(x * world[5] - y * world[4]) / determinant,
                     (world[0] * y - world[1] * x) / determinant, 0};
    if (!rect->contains({local.x, local.y}) ||
        (!region.include_max_x && local.x >= rect->x + rect->width) ||
        (!region.include_max_y && local.y >= rect->y + rect->height))
        return std::nullopt;
    const Vec2 uv{(local.x - rect->x) / rect->width, (local.y - rect->y) / rect->height};
    if (!polygon_contains(region.polygon, remap_uv(region.polygon_uv, uv)))
        return std::nullopt;
    return SpatialHitResult{node,         region.id,
                            local,        transform_point(world, local),
                            std::nullopt, remap_uv(region.source_uv, uv),
                            std::nullopt};
}

std::optional<SpatialHitResult> pick_world_hit(const std::vector<SpatialPickCandidate>& candidates)
{
    float occlusion = std::numeric_limits<float>::infinity();
    for (const auto& candidate : candidates) {
        if (!std::isfinite(candidate.distance) || candidate.distance < 0)
            continue;
        if (candidate.opaque_occluder)
            occlusion = std::min(occlusion, candidate.distance);
    }
    const SpatialPickCandidate* nearest = nullptr;
    for (const auto& candidate : candidates) {
        if (!candidate.hit || !std::isfinite(candidate.distance) || candidate.distance < 0 ||
            candidate.distance > occlusion)
            continue;
        if (!nearest || candidate.input_order > nearest->input_order ||
            (candidate.input_order == nearest->input_order &&
             candidate.distance < nearest->distance))
            nearest = &candidate;
    }
    return nearest ? nearest->hit : std::nullopt;
}

namespace {

Vec2 lerp_uv(Vec2 a, Vec2 b, double t)
{
    return {static_cast<float>(std::lerp(double{a.x}, double{b.x}, t)),
            static_cast<float>(std::lerp(double{a.y}, double{b.y}, t))};
}

// Clip the boundary of a potentially concave polygon to a covered raster run.
// Do not use a single clipped polygon: a concave intersection can be disconnected.
template<class Emit>
void visit_clipped_region_edges(std::span<const Vec2> polygon, Rect cell, const Emit& emit)
{
    const auto right = cell.x + cell.width, bottom = cell.y + cell.height;
    const std::array<Vec2, 4> corners{
        {{cell.x, cell.y}, {right, cell.y}, {right, bottom}, {cell.x, bottom}}};
    if (polygon.empty()) {
        for (std::size_t i = 0; i < corners.size(); ++i)
            emit(corners[i], corners[(i + 1) % corners.size()]);
        return;
    }
    // Polygon edges clipped against the cell's four half-planes.
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        const auto a = polygon[i], b = polygon[(i + 1) % polygon.size()];
        double lo = 0, hi = 1;
        const auto clip = [&](double x, double y) {
            if (x < 0 && y < 0)
                return false;
            if (x < 0)
                lo = std::max(lo, x / (x - y));
            else if (y < 0)
                hi = std::min(hi, x / (x - y));
            return lo <= hi;
        };
        if (clip(a.x - cell.x, b.x - cell.x) && clip(right - a.x, right - b.x) &&
            clip(a.y - cell.y, b.y - cell.y) && clip(bottom - a.y, bottom - b.y))
            emit(lerp_uv(a, b, lo), lerp_uv(a, b, hi));
    }
    // Cell edges split at polygon intersections; keep only interior intervals.
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const auto a = corners[i], b = corners[(i + 1) % corners.size()];
        std::array<double, max_input_region_polygon_vertices + 2> splits{};
        std::size_t count = 2;
        splits[1] = 1;
        for (std::size_t j = 0; j < polygon.size(); ++j) {
            const auto c = polygon[j], d = polygon[(j + 1) % polygon.size()];
            const auto c_side = orientation(a, b, c), d_side = orientation(a, b, d);
            if ((c_side < 0 && d_side < 0) || (c_side > 0 && d_side > 0) || c_side == d_side)
                continue;
            const auto p = lerp_uv(c, d, c_side / (c_side - d_side));
            const auto t = a.x != b.x ? (double{p.x} - a.x) / (double{b.x} - a.x)
                                      : (double{p.y} - a.y) / (double{b.y} - a.y);
            if (t > 0 && t < 1)
                splits[count++] = t;
        }
        std::sort(splits.begin(), splits.begin() + count);
        for (std::size_t j = 1; j < count; ++j)
            if (splits[j] > splits[j - 1] &&
                polygon_contains(polygon, lerp_uv(a, b, (splits[j] + splits[j - 1]) / 2)))
                emit(lerp_uv(a, b, splits[j - 1]), lerp_uv(a, b, splits[j]));
    }
}

template<class Emit, class LowerBound>
void visit_region_edges(const InputRegion& region,
                        const std::optional<InputRegionRasterCoverage>& raster, Rect window,
                        const Emit& emit, const LowerBound& lower_bound, const double& best,
                        bool merge_full)
{
    const auto visit_cell = [&](Rect cell) {
        const auto& crop = region.polygon_uv;
        if (region.polygon.empty() || crop == Rect{0, 0, 1, 1}) {
            visit_clipped_region_edges(region.polygon, cell, emit);
            return;
        }
        const auto start = remap_uv(crop, {cell.x, cell.y});
        visit_clipped_region_edges(
            region.polygon, {start.x, start.y, cell.width * crop.width, cell.height * crop.height},
            [&](Vec2 a, Vec2 b) {
                const auto inverse = [&](Vec2 p) {
                    return Vec2{(p.x - crop.x) / crop.width, (p.y - crop.y) / crop.height};
                };
                emit(inverse(a), inverse(b));
            });
    };
    if (!region.alpha_mask && !region.sample_visual_alpha) {
        if (!region.polygon.empty() && region.polygon_uv == Rect{0, 0, 1, 1}) {
            for (std::size_t i = 0; i < region.polygon.size(); ++i)
                emit(region.polygon[i], region.polygon[(i + 1) % region.polygon.size()]);
            return;
        }
        visit_cell({0, 0, 1, 1});
        return;
    }
    if (!raster || !raster->sample || !raster->width || !raster->height ||
        raster->width > UINT16_MAX || raster->height > UINT16_MAX || !std::isfinite(window.x) ||
        !std::isfinite(window.y) || !std::isfinite(window.width) || !std::isfinite(window.height))
        return;
    const auto left = std::max(0.f, window.x), top = std::max(0.f, window.y);
    const auto right = std::min(1.f, window.x + window.width);
    const auto bottom = std::min(1.f, window.y + window.height);
    if (left > right || top > bottom)
        return;
    const auto& uv = region.source_uv;
    const auto start = remap_uv(uv, {left, top}), end = remap_uv(uv, {right, bottom});
    // Include cells touching the search window at a shared edge.
    const auto first = [](float value, std::uint32_t size) {
        return static_cast<std::uint32_t>(
            std::clamp(std::floor(double{value} * size) - 1, 0.0, static_cast<double>(size - 1)));
    };
    const auto last = [](float value, std::uint32_t size) {
        return static_cast<std::uint32_t>(
            std::clamp(std::floor(double{value} * size), 0.0, static_cast<double>(size - 1)));
    };
    const auto x0 = first(start.x, raster->width), x1 = last(end.x, raster->width);
    const auto y0 = first(start.y, raster->height), y1 = last(end.y, raster->height);
    const auto cell_rect = [&](std::uint32_t x, std::uint32_t y, std::uint32_t right,
                               std::uint32_t bottom) -> std::optional<Rect> {
        const auto u0 = std::max(0.0, (static_cast<double>(x) / raster->width - uv.x) / uv.width);
        const auto u1 =
            std::min(1.0, (static_cast<double>(right) / raster->width - uv.x) / uv.width);
        const auto v0 = std::max(0.0, (static_cast<double>(y) / raster->height - uv.y) / uv.height);
        const auto v1 =
            std::min(1.0, (static_cast<double>(bottom) / raster->height - uv.y) / uv.height);
        if (u0 >= u1 || v0 >= v1)
            return std::nullopt;
        return Rect{static_cast<float>(u0), static_cast<float>(v0), static_cast<float>(u1 - u0),
                    static_cast<float>(v1 - v0)};
    };
    // Leaf row runs retain the original exact sampling predicate.
    const auto scan = [&](std::uint32_t left, std::uint32_t top, std::uint32_t right,
                          std::uint32_t bottom, bool full) {
        for (std::uint32_t y = top; y < bottom; ++y) {
            const auto covered = [&](std::uint32_t x) {
                return full ||
                       alpha_admits(
                           region, raster->sample({static_cast<float>((x + .5) / raster->width),
                                                   static_cast<float>((y + .5) / raster->height)}));
            };
            for (std::uint32_t x = left; x < right;) {
                if (!covered(x)) {
                    ++x;
                    continue;
                }
                const auto run = x++;
                while (x < right && covered(x))
                    ++x;
                if (const auto cell = cell_rect(run, y, x, y + 1))
                    visit_cell(*cell);
            }
        }
    };
    constexpr std::uint32_t leaf_side = 16;
    if (std::uint64_t{x1 - x0 + 1} * (y1 - y0 + 1) <= leaf_side * leaf_side) {
        scan(x0, y0, x1 + 1, y1 + 1, false);
        return;
    }
    struct Block {
        std::uint32_t x, y, side;
        double distance;
    };
    const auto bounds = [&](std::uint32_t x, std::uint32_t y, std::uint32_t side) {
        return cell_rect(std::max(x, x0), std::max(y, y0), std::min(x + side, x1 + 1),
                         std::min(y + side, y1 + 1));
    };
    const auto block = [&](std::uint32_t x, std::uint32_t y,
                           std::uint32_t side) -> std::optional<Block> {
        if (x > x1 || y > y1 || x + side <= x0 || y + side <= y0)
            return std::nullopt;
        const auto cell = bounds(x, y, side);
        if (!cell)
            return std::nullopt;
        return Block{x, y, side, lower_bound(*cell)};
    };
    const auto visit = [&](const auto& self, Block current, bool known_full) -> void {
        if (current.distance > best)
            return;
        const auto [x, y, side, _] = current;
        const auto classification = known_full         ? std::optional{true}
                                    : raster->classify ? raster->classify(x, y, side)
                                                       : std::nullopt;
        if (classification == false)
            return;
        // Canvas exact admission has already failed, so the closest point
        // in a solid covered block is on its boundary (or polygon clip).
        // World keeps row edges for visibility tests against opaque geometry.
        if (merge_full && classification == true) {
            if (const auto cell = bounds(x, y, side))
                visit_cell(*cell);
            return;
        }
        if (side <= leaf_side) {
            scan(std::max(x, x0), std::max(y, y0), std::min(x + side, x1 + 1),
                 std::min(y + side, y1 + 1), classification == true);
            return;
        }
        std::array<Block, 4> children{};
        std::size_t count = 0;
        const auto half = side / 2;
        for (const auto dy : {0u, half})
            for (const auto dx : {0u, half})
                if (const auto child = block(x + dx, y + dy, half))
                    children[count++] = *child;
        // Visit the nearest conservative projected bounds first. A later
        // block can only be pruned when its lower bound exceeds a real hit.
        // At most four children: a bounded insertion sort avoids libstdc++'s
        // generic 16-element insertion-sort threshold and its GCC 12/13
        // optimized array-bounds diagnostic on this fixed-size array.
        for (std::size_t i = 1; i < count; ++i) {
            const auto child = children[i];
            auto j = i;
            while (j > 0 &&
                   std::tie(child.distance, child.y, child.x) <
                       std::tie(children[j - 1].distance, children[j - 1].y, children[j - 1].x)) {
                children[j] = children[j - 1];
                --j;
            }
            children[j] = child;
        }
        for (std::size_t i = 0; i < count; ++i)
            self(self, children[i], classification == true);
    };
    if (const auto root = block(0, 0, std::bit_ceil(std::max(raster->width, raster->height))))
        visit(visit, *root, false);
}

// Distance to an expanded screen-space AABB is a conservative lower bound on
// distance to every projected point in the block. Include float-rounding slack
// so an exact tolerance-boundary hit is never rejected by the acceleration.
double projected_bounds_distance(Vec2 pointer, std::span<const Vec2> points)
{
    double min_x = points.front().x, max_x = min_x;
    double min_y = points.front().y, max_y = min_y;
    for (const auto point : points) {
        if (!std::isfinite(point.x) || !std::isfinite(point.y))
            return 0;
        min_x = std::min(min_x, double{point.x});
        max_x = std::max(max_x, double{point.x});
        min_y = std::min(min_y, double{point.y});
        max_y = std::max(max_y, double{point.y});
    }
    const auto slack =
        16 * std::numeric_limits<float>::epsilon() *
        std::max({1., std::abs(min_x), std::abs(max_x), std::abs(min_y), std::abs(max_y)});
    const auto dx = std::max({0., min_x - pointer.x - slack, pointer.x - max_x - slack});
    const auto dy = std::max({0., min_y - pointer.y - slack, pointer.y - max_y - slack});
    return dx * dx + dy * dy;
}

std::array<Vec2, 4> block_corners(Rect cell)
{
    return {{{cell.x, cell.y},
             {cell.x + cell.width, cell.y},
             {cell.x + cell.width, cell.y + cell.height},
             {cell.x, cell.y + cell.height}}};
}

Rect bounds_of_uvs(std::span<const Vec2> points)
{
    auto min_x = points.front().x, max_x = min_x;
    auto min_y = points.front().y, max_y = min_y;
    for (const auto p : points) {
        min_x = std::min(min_x, p.x);
        min_y = std::min(min_y, p.y);
        max_x = std::max(max_x, p.x);
        max_y = std::max(max_y, p.y);
    }
    return {min_x, min_y, max_x - min_x, max_y - min_y};
}

std::array<Vec2, 4> tolerance_corners(Vec2 point, float tolerance)
{
    return {{{point.x - tolerance, point.y - tolerance},
             {point.x + tolerance, point.y - tolerance},
             {point.x + tolerance, point.y + tolerance},
             {point.x - tolerance, point.y + tolerance}}};
}

std::optional<InputRegionRasterCoverage> region_raster(const InputRegionRasterSampler& sampler,
                                                       StageOccurrenceId node,
                                                       const InputRegion& region)
{
    return sampler && (region.alpha_mask || region.sample_visual_alpha) ? sampler(node, region)
                                                                        : std::nullopt;
}

InputRegionRasterSampler exact_raster_adapter(const CanvasAlphaSampler& alpha)
{
    if (!alpha)
        return {};
    return [&alpha](StageOccurrenceId node,
                    const InputRegion& region) -> std::optional<InputRegionRasterCoverage> {
        return InputRegionRasterCoverage{
            0, 0, [&alpha, node, &region](Vec2 uv) { return alpha(node, region, uv); }};
    };
}

} // namespace

std::optional<SpatialHitResult> pick_canvas_output(const CanvasStageOutputFrame& output,
                                                   Vec2 pointer, const CanvasAlphaSampler& alpha)
{
    return pick_canvas_output(output, pointer, exact_raster_adapter(alpha));
}

std::optional<SpatialHitResult> pick_canvas_output(const CanvasStageOutputFrame& output,
                                                   Vec2 pointer,
                                                   const InputRegionRasterSampler& raster)
{
    if (!output.admits_input || !output.viewport.contains(pointer))
        return std::nullopt;
    const CanvasInputTarget* exact_target = nullptr;
    std::optional<SpatialHitResult> exact;
    for (const auto& target : output.regions) {
        if (exact_target &&
            cross_owner_priority(target.region) <= cross_owner_priority(exact_target->region))
            continue;
        const auto inverse = inverse_affine(target.view);
        if (!inverse)
            continue;
        const auto p = transform_point(*inverse, {pointer.x, pointer.y, 0});
        // Geometry supplies the exact source UV before consulting the owning
        // sprite's current alpha sample. Missing samples never admit input.
        auto hit = pick_canvas_region(target.node, target.region, {p.x, p.y}, target.world, 1.0f);
        if (!hit)
            continue;
        if (target.region.alpha_mask || target.region.sample_visual_alpha) {
            const auto coverage = region_raster(raster, target.node, target.region);
            if (!coverage || !coverage->sample || !hit->uv ||
                !alpha_admits(target.region, coverage->sample(*hit->uv)))
                continue;
        }
        exact_target = &target;
        exact = std::move(hit);
    }
    if (exact)
        return exact;

    // Output coordinates are already project reference pixels. Projecting the edge
    // accounts for rotation, shear, nonuniform scale, camera zoom and sub-viewports.
    const CanvasInputTarget* tolerant_target = nullptr;
    std::optional<SpatialHitResult> tolerant;
    for (const auto& target : output.regions) {
        const auto& region = target.region;
        const auto* rect = std::get_if<Rect>(&region.shape);
        if (!rect || !region.admits_input || !valid_region(region) ||
            region.hit_tolerance_px == 0 ||
            (tolerant_target &&
             cross_owner_priority(region) <= cross_owner_priority(tolerant_target->region)))
            continue;
        const auto projected = multiply(target.view, target.world);
        if (!inverse_affine(projected) || !invertible_canvas_projection(projected))
            continue;
        const auto local = [&](Vec2 uv) {
            return Vec3{rect->x + rect->width * uv.x, rect->y + rect->height * uv.y, 0};
        };
        const auto coverage = region_raster(raster, target.node, region);
        auto window = tolerance_corners(pointer, region.hit_tolerance_px);
        const auto det = projected[0] * projected[5] - projected[1] * projected[4];
        for (auto& p : window) {
            const auto x = p.x - projected[12], y = p.y - projected[13];
            p = {((x * projected[5] - y * projected[4]) / det - rect->x) / rect->width,
                 ((projected[0] * y - projected[1] * x) / det - rect->y) / rect->height};
        }
        double best = static_cast<double>(region.hit_tolerance_px) * region.hit_tolerance_px;
        std::optional<Vec2> nearest;
        visit_region_edges(
            region, coverage, bounds_of_uvs(window),
            [&](Vec2 u, Vec2 v) {
                const auto a = transform_point(projected, local(u));
                const auto b = transform_point(projected, local(v));
                const double ax = static_cast<double>(a.x) - pointer.x;
                const double ay = static_cast<double>(a.y) - pointer.y;
                const double dx = static_cast<double>(b.x) - a.x;
                const double dy = static_cast<double>(b.y) - a.y;
                const double length_squared = dx * dx + dy * dy;
                if (!(length_squared > 0 && std::isfinite(length_squared)))
                    return;
                const auto t = std::clamp(-(ax * dx + ay * dy) / length_squared, 0.0, 1.0);
                const auto x = ax + t * dx, y = ay + t * dy;
                const auto distance = x * x + y * y;
                if (distance <= best) {
                    best = distance;
                    nearest = Vec2{static_cast<float>(u.x + t * (v.x - u.x)),
                                   static_cast<float>(u.y + t * (v.y - u.y))};
                }
            },
            [&](Rect cell) {
                auto points = block_corners(cell);
                for (auto& point : points) {
                    const auto projected_point = transform_point(projected, local(point));
                    point = {projected_point.x, projected_point.y};
                }
                return projected_bounds_distance(pointer, points);
            },
            best, true);
        if (!nearest)
            continue;
        const auto p = local(*nearest);
        tolerant_target = &target;
        tolerant = SpatialHitResult{target.node,
                                    region.id,
                                    p,
                                    transform_point(target.world, p),
                                    std::nullopt,
                                    remap_uv(region.source_uv, *nearest),
                                    std::nullopt};
    }
    return tolerant;
}

namespace {

std::optional<float> plane_distance(const SpatialRay& ray, const Mat4& inverse)
{
    const auto origin = transform_point(inverse, ray.origin);
    const auto direction = transform_vector(inverse, ray.direction);
    const auto length = std::hypot(direction.x, direction.y, direction.z);
    if (!std::isfinite(length) || std::abs(direction.z) <= 1e-6f * length)
        return std::nullopt;
    const auto distance = -origin.z / direction.z;
    if (!std::isfinite(distance) || distance < ray.minimum_distance ||
        distance > ray.maximum_distance)
        return std::nullopt;
    return distance;
}

float opaque_depth(const WorldStageOutputFrame& output, const SpatialRay& ray)
{
    float depth = std::numeric_limits<float>::infinity();
    for (const auto& draw : output.draws) {
        if (draw.transparent || std::holds_alternative<WorldModelPrimitive>(draw.attachment))
            continue;
        const auto hit = std::visit(
            [&](const auto& shape) {
                if constexpr (std::is_same_v<std::decay_t<decltype(shape)>, Rect>)
                    return intersect_rectangle(ray, draw.world, shape);
                else
                    return intersect_box(ray, draw.world, shape.minimum, shape.maximum);
            },
            draw.shape);
        if (hit)
            depth = std::min(depth, hit->distance);
    }
    return depth;
}

// Clip before dividing by W, including the viewport and near/far planes.
std::optional<std::array<Vec2, 2>> project_region_edge(const Mat4& matrix, Rect viewport, Vec3 a,
                                                       Vec3 b)
{
    const auto clip = [&](Vec3 p) {
        const auto xyz = transform_point(matrix, p);
        return std::array<double, 4>{
            xyz.x, xyz.y, xyz.z, matrix[3] * p.x + matrix[7] * p.y + matrix[11] * p.z + matrix[15]};
    };
    const auto start = clip(a), end = clip(b);
    if (!std::ranges::all_of(start, [](double v) { return std::isfinite(v); }) ||
        !std::ranges::all_of(end, [](double v) { return std::isfinite(v); }))
        return std::nullopt;
    double lo = 0, hi = 1;
    const auto plane = [&](double x, double y) {
        if (x < 0 && y < 0)
            return false;
        if (x < 0)
            lo = std::max(lo, x / (x - y));
        else if (y < 0)
            hi = std::min(hi, x / (x - y));
        return lo <= hi;
    };
    if (!plane(start[3] - 1e-6, end[3] - 1e-6))
        return std::nullopt;
    for (std::size_t i = 0; i < 3; ++i)
        if (!plane(start[3] + start[i], end[3] + end[i]) ||
            !plane(start[3] - start[i], end[3] - end[i]))
            return std::nullopt;
    const auto screen = [&](double t) {
        const auto x = std::lerp(start[0], end[0], t);
        const auto y = std::lerp(start[1], end[1], t);
        const auto w = std::lerp(start[3], end[3], t);
        return Vec2{static_cast<float>(viewport.x + (x / w + 1) * viewport.width / 2),
                    static_cast<float>(viewport.y + (1 - y / w) * viewport.height / 2)};
    };
    return std::array{screen(lo), screen(hi)};
}

std::optional<SpatialHitResult> tolerant_world_region(const WorldStageOutputFrame& output,
                                                      const WorldInputTarget& target, Vec2 pointer,
                                                      const SpatialRay& pointer_ray,
                                                      float occlusion,
                                                      const InputRegionRasterSampler& raster)
{
    const auto& region = target.region;
    const auto* rect = std::get_if<Rect>(&region.shape);
    const auto inverse = inverse_affine(target.world);
    if (!rect || !inverse || !region.admits_input || !valid_region(region) ||
        region.hit_tolerance_px <= 0 || target.panel_bounds)
        return std::nullopt;
    // Do not reach around a foreground opaque object using click forgiveness.
    const auto pointer_distance = plane_distance(pointer_ray, *inverse);
    if (std::isfinite(occlusion) &&
        (!pointer_distance || *pointer_distance > occlusion + 1e-5f * std::max(1.f, occlusion)))
        return std::nullopt;
    const auto matrix =
        multiply(multiply(output.matrices.projection, output.matrices.view), target.world);
    const auto local = [&](Vec2 uv) {
        return Vec3{rect->x + uv.x * rect->width, rect->y + (1 - uv.y) * rect->height, 0};
    };
    const auto coverage = region_raster(raster, target.node, region);
    Rect search{0, 0, 1, 1};
    if (coverage) {
        auto window = tolerance_corners(pointer, region.hit_tolerance_px);
        bool bounded = true;
        for (auto& p : window) {
            p.x = std::clamp(p.x, output.viewport.x, output.viewport.x + output.viewport.width);
            p.y = std::clamp(p.y, output.viewport.y, output.viewport.y + output.viewport.height);
            const auto ray = camera_ray(output.projection, output.camera_world, output.viewport, p);
            const auto depth = ray ? plane_distance(*ray, *inverse) : std::nullopt;
            if (!ray || !depth) {
                // A frustum/plane crossing can make the projected window unbounded.
                // Use the full mask rather than underestimating its visible coverage.
                bounded = false;
                break;
            }
            const Vec3 world{ray->origin.x + *depth * ray->direction.x,
                             ray->origin.y + *depth * ray->direction.y,
                             ray->origin.z + *depth * ray->direction.z};
            const auto position = transform_point(*inverse, world);
            p = {(position.x - rect->x) / rect->width, 1 - (position.y - rect->y) / rect->height};
        }
        if (bounded)
            search = bounds_of_uvs(window);
    }
    double best = static_cast<double>(region.hit_tolerance_px) * region.hit_tolerance_px;
    std::optional<SpatialHitResult> result;
    visit_region_edges(
        region, coverage, search,
        [&](Vec2 u, Vec2 v) {
            const auto segment = project_region_edge(matrix, output.viewport, local(u), local(v));
            if (!segment)
                return;
            const auto a = (*segment)[0], b = (*segment)[1];
            const double dx = static_cast<double>(b.x) - a.x, dy = static_cast<double>(b.y) - a.y;
            const double ax = static_cast<double>(a.x) - pointer.x;
            const double ay = static_cast<double>(a.y) - pointer.y;
            const double length_squared = dx * dx + dy * dy;
            if (!(length_squared > 0 && std::isfinite(length_squared)))
                return;
            const auto t = std::clamp(-(ax * dx + ay * dy) / length_squared, 0.0, 1.0);
            const auto x = ax + t * dx, y = ay + t * dy;
            const auto distance_squared = x * x + y * y;
            if (distance_squared > best)
                return;
            const Vec2 nearest{std::clamp(static_cast<float>(pointer.x + x), output.viewport.x,
                                          output.viewport.x + output.viewport.width),
                               std::clamp(static_cast<float>(pointer.y + y), output.viewport.y,
                                          output.viewport.y + output.viewport.height)};
            const auto sample =
                camera_ray(output.projection, output.camera_world, output.viewport, nearest);
            if (!sample)
                return;
            const auto depth = plane_distance(*sample, *inverse);
            if (!depth)
                return;
            const auto blocker = opaque_depth(output, *sample);
            if (*depth > blocker + 1e-5f * std::max(1.f, blocker))
                return;
            const Vec3 world{sample->origin.x + *depth * sample->direction.x,
                             sample->origin.y + *depth * sample->direction.y,
                             sample->origin.z + *depth * sample->direction.z};
            auto point = transform_point(*inverse, world);
            point.z = 0;
            const Vec2 uv{std::clamp((point.x - rect->x) / rect->width, 0.f, 1.f),
                          std::clamp(1 - (point.y - rect->y) / rect->height, 0.f, 1.f)};
            const auto length = std::hypot((*inverse)[2], (*inverse)[6], (*inverse)[10]);
            if (!(length > 0 && std::isfinite(length)))
                return;
            best = distance_squared;
            result = SpatialHitResult{
                target.node,
                region.id,
                point,
                world,
                *depth,
                remap_uv(region.source_uv, uv),
                Vec3{(*inverse)[2] / length, (*inverse)[6] / length, (*inverse)[10] / length}};
        },
        [&](Rect cell) {
            auto points = block_corners(cell);
            for (auto& point : points) {
                const auto position = local(point);
                const auto xyz = transform_point(matrix, position);
                const auto w = matrix[3] * position.x + matrix[7] * position.y +
                               matrix[11] * position.z + matrix[15];
                // A rectangle crossing the perspective singularity is not
                // bounded by its projected corners. Keep the exact fallback.
                if (!(w > 1e-6f && std::isfinite(w)))
                    return 0.;
                point = {static_cast<float>(output.viewport.x +
                                            (double{xyz.x} / w + 1) * output.viewport.width / 2),
                         static_cast<float>(output.viewport.y +
                                            (1 - double{xyz.y} / w) * output.viewport.height / 2)};
            }
            return projected_bounds_distance(pointer, points);
        },
        best, false);
    return result;
}

} // namespace

std::optional<SpatialHitResult> pick_world_output(const WorldStageOutputFrame& output, Vec2 pointer,
                                                  const CanvasAlphaSampler& alpha)
{
    return pick_world_output(output, pointer, exact_raster_adapter(alpha));
}

std::optional<SpatialHitResult> pick_world_output(const WorldStageOutputFrame& output, Vec2 pointer,
                                                  const InputRegionRasterSampler& raster)
{
    if (!output.admits_input || !output.viewport.contains(pointer))
        return std::nullopt;
    const auto ray = camera_ray(output.projection, output.camera_world, output.viewport, pointer);
    if (!ray)
        return std::nullopt;
    std::vector<SpatialPickCandidate> candidates;
    for (const auto& target : output.regions) {
        auto hit = pick_input_region(target.node, target.region, *ray, target.world, 1.0f);
        if (!hit)
            continue;
        if (target.region.alpha_mask || target.region.sample_visual_alpha) {
            const auto coverage = region_raster(raster, target.node, target.region);
            if (!coverage || !coverage->sample || !hit->uv ||
                !alpha_admits(target.region, coverage->sample(*hit->uv)))
                continue;
        }
        if (target.panel_bounds) {
            const auto panel = intersect_rectangle(*ray, target.world, *target.panel_bounds);
            if (!panel)
                continue;
            hit->uv = panel->uv;
        }
        candidates.push_back({hit, *hit->ray_distance, false, cross_owner_priority(target.region)});
    }
    const auto occlusion = opaque_depth(output, *ray);
    if (std::isfinite(occlusion))
        candidates.push_back({std::nullopt, occlusion, true});
    if (const auto exact = pick_world_hit(candidates))
        return exact;
    candidates.clear();
    for (const auto& target : output.regions)
        if (auto hit = tolerant_world_region(output, target, pointer, *ray, occlusion, raster))
            candidates.push_back(
                {hit, *hit->ray_distance, false, cross_owner_priority(target.region)});
    return pick_world_hit(candidates);
}

bool stage_output_miss_passes(const StageSnapshot& snapshot, const StageMountKey& stage)
{
    return std::ranges::any_of(snapshot.outputs, [&](const auto& output) {
        const auto* viewport = std::get_if<ViewportOutput>(&output.target);
        return output.stage == stage && viewport && viewport->miss_pass_through;
    });
}

std::optional<StageStackHit>
pick_admitting_stage_stack(const StageSnapshot* snapshot, std::size_t output_count, Vec2 pointer,
                           const std::function<StageStackInputOutput(std::size_t)>& describe,
                           const std::function<std::optional<SpatialHitResult>(std::size_t)>& pick)
{
    for (std::size_t i = output_count; i > 0; --i) {
        const auto output = describe(i - 1);
        if (!output.admits_input || !output.viewport.contains(pointer))
            continue;
        if (auto hit = pick(i - 1))
            return StageStackHit{i - 1, std::move(*hit)};
        if (!snapshot || !stage_output_miss_passes(*snapshot, output.stage))
            break;
    }
    return std::nullopt;
}

namespace {

struct CoverageBounds {
    float left, top, right, bottom;

    bool empty() const { return left > right || top > bottom; }
    Vec2 center() const { return {std::midpoint(left, right), std::midpoint(top, bottom)}; }
    void include(Vec2 p)
    {
        left = std::min(left, p.x);
        top = std::min(top, p.y);
        right = std::max(right, p.x);
        bottom = std::max(bottom, p.y);
    }
};

CoverageBounds bounds(Rect rect)
{
    return {rect.x, rect.y, rect.x + rect.width, rect.y + rect.height};
}

CoverageBounds intersect(CoverageBounds a, CoverageBounds b)
{
    return {std::max(a.left, b.left), std::max(a.top, b.top), std::min(a.right, b.right),
            std::min(a.bottom, b.bottom)};
}

bool strictly_contains(CoverageBounds a, CoverageBounds b)
{
    // Strict containment also accounts for half-open region edges and avoids
    // claiming a proof when two float-projected boundaries merely coincide.
    return a.left < b.left && a.top < b.top && a.right > b.right && a.bottom > b.bottom;
}

// Exhaust an axis-aligned covering arrangement, not a finite pointer sample.
// At every vertical boundary and in each open slab the active rectangles are
// constant. Strict blocker interiors deliberately leave boundary cases unproved.
bool rectangles_cover(CoverageBounds target, const std::vector<CoverageBounds>& blockers)
{
    if (target.empty())
        return true;
    if (std::ranges::any_of(blockers, [&](auto b) { return strictly_contains(b, target); }))
        return true;
    if (blockers.size() > 256)
        return false;
    std::vector<float> xs{target.left, target.right};
    for (const auto b : blockers)
        for (const auto x : {b.left, b.right})
            if (x > target.left && x < target.right)
                xs.push_back(x);
    std::ranges::sort(xs);
    xs.erase(std::unique(xs.begin(), xs.end()), xs.end());
    const auto vertical_cover = [&](double x) {
        std::vector<std::pair<float, float>> ys;
        for (const auto b : blockers)
            if (b.left < x && x < b.right)
                ys.emplace_back(b.top, b.bottom);
        std::ranges::sort(ys);
        float reached = target.top;
        for (const auto& [lo, hi] : ys) {
            if (lo >= reached)
                break;
            reached = std::max(reached, hi);
            if (reached > target.bottom)
                return true;
        }
        return false;
    };
    for (std::size_t i = 0; i < xs.size(); ++i) {
        if (!vertical_cover(xs[i]))
            return false;
        if (i && !vertical_cover(std::midpoint(double{xs[i - 1]}, double{xs[i]})))
            return false;
    }
    return true;
}

bool masked(const InputRegion& region) { return region.alpha_mask || region.sample_visual_alpha; }

bool matches(const InputRegion& region, const compiled::ResolvedHotspotTarget& target)
{
    return region.target && *region.target == target;
}

CoverageBounds canvas_bounds(const CanvasInputTarget& target, bool tolerance)
{
    const auto* rect = std::get_if<Rect>(&target.region.shape);
    if (!rect)
        return {1, 1, 0, 0};
    const auto matrix = multiply(target.view, target.world);
    CoverageBounds result{INFINITY, INFINITY, -INFINITY, -INFINITY};
    for (float x : {rect->x, rect->x + rect->width})
        for (float y : {rect->y, rect->y + rect->height}) {
            const auto p = transform_point(matrix, {x, y, 0});
            result.include({p.x, p.y});
        }
    const auto t = tolerance ? target.region.hit_tolerance_px : 0.f;
    return {result.left - t, result.top - t, result.right + t, result.bottom + t};
}

std::vector<Vec2> canvas_region_candidates(const CanvasInputTarget& entry)
{
    const auto* rect = std::get_if<Rect>(&entry.region.shape);
    const auto triangles = input_region_highlight_triangles(entry.region);
    if (!rect || !triangles)
        return {};
    const auto matrix = multiply(entry.view, entry.world);
    std::vector<Vec2> points;
    for (const auto& triangle : *triangles) {
        std::array<Vec2, 3> screen;
        for (std::size_t i = 0; i < screen.size(); ++i) {
            const auto p = transform_point(matrix, {rect->x + triangle[i].x * rect->width,
                                                    rect->y + triangle[i].y * rect->height, 0});
            screen[i] = {p.x, p.y};
        }
        const Vec2 center{(screen[0].x + screen[1].x + screen[2].x) / 3,
                          (screen[0].y + screen[1].y + screen[2].y) / 3};
        points.push_back(center);
        for (std::size_t i = 0; i < screen.size(); ++i) {
            const auto a = screen[i], b = screen[(i + 1) % screen.size()];
            const Vec2 edge{std::midpoint(a.x, b.x), std::midpoint(a.y, b.y)};
            points.push_back(a);
            points.push_back(edge);
            points.push_back({std::lerp(a.x, center.x, .01f), std::lerp(a.y, center.y, .01f)});
            points.push_back(
                {std::lerp(edge.x, center.x, .01f), std::lerp(edge.y, center.y, .01f)});
        }
    }
    return points;
}

InputBox enclosing_box(const std::variant<Rect, InputBox>& shape)
{
    if (const auto* rect = std::get_if<Rect>(&shape))
        return {{rect->x, rect->y, 0}, {rect->x + rect->width, rect->y + rect->height, 0}};
    return std::get<InputBox>(shape);
}

struct WorldCoverage {
    CoverageBounds projected;
    std::vector<Vec2> corners;
    float min_depth = INFINITY;
    float max_depth = -INFINITY;
    bool entirely_in_depth = true;
};

WorldCoverage world_coverage(const WorldStageOutputFrame& frame, const Mat4& world,
                             const std::variant<Rect, InputBox>& shape, float tolerance)
{
    const auto box = enclosing_box(shape);
    const auto view = multiply(frame.matrices.view, world);
    const auto clip = multiply(frame.matrices.projection, view);
    WorldCoverage result{{INFINITY, INFINITY, -INFINITY, -INFINITY}, {}};
    std::array<bool, 6> outside{true, true, true, true, true, true};
    for (float x : {box.minimum.x, box.maximum.x})
        for (float y : {box.minimum.y, box.maximum.y})
            for (float z : {box.minimum.z, box.maximum.z}) {
                const auto p = transform_point(clip, {x, y, z});
                const auto w = clip[3] * x + clip[7] * y + clip[11] * z + clip[15];
                const auto depth = -transform_point(view, {x, y, z}).z;
                result.min_depth = std::min(result.min_depth, depth);
                result.max_depth = std::max(result.max_depth, depth);
                // World tolerance is measured in pixels as well; expand the
                // side planes before attempting a conservative frustum proof.
                const auto margin_x = 2 * tolerance / frame.viewport.width;
                const auto margin_y = 2 * tolerance / frame.viewport.height;
                outside[0] &= p.x < -w * (1 + margin_x);
                outside[1] &= p.x > w * (1 + margin_x);
                outside[2] &= p.y < -w * (1 + margin_y);
                outside[3] &= p.y > w * (1 + margin_y);
                outside[4] &= p.z < -w;
                outside[5] &= p.z > w;
                if (w <= 0 || p.z <= -w || p.z >= w) {
                    result.entirely_in_depth = false;
                    continue;
                }
                const Vec2 screen{frame.viewport.x + (p.x / w + 1) * frame.viewport.width / 2,
                                  frame.viewport.y + (1 - p.y / w) * frame.viewport.height / 2};
                result.corners.push_back(screen);
                result.projected.include(screen);
            }
    if (std::ranges::any_of(outside, [](bool b) { return b; })) {
        result.projected = {1, 1, 0, 0};
        return result;
    }
    // A bound crossing the near plane may cover the whole viewport.
    if (!result.entirely_in_depth) {
        result.projected = bounds(frame.viewport);
        return result;
    }
    result.projected.left -= tolerance;
    result.projected.top -= tolerance;
    result.projected.right += tolerance;
    result.projected.bottom += tolerance;
    result.projected = intersect(result.projected, bounds(frame.viewport));
    return result;
}

std::vector<Vec2> convex_hull(std::vector<Vec2> points)
{
    std::ranges::sort(points,
                      [](Vec2 a, Vec2 b) { return std::tie(a.x, a.y) < std::tie(b.x, b.y); });
    points.erase(std::unique(points.begin(), points.end()), points.end());
    if (points.size() < 3)
        return {};
    std::vector<Vec2> hull;
    for (const auto p : points) {
        while (hull.size() >= 2 && orientation(hull[hull.size() - 2], hull.back(), p) <= 0)
            hull.pop_back();
        hull.push_back(p);
    }
    const auto lower = hull.size();
    for (auto it = points.rbegin() + 1; it != points.rend(); ++it) {
        while (hull.size() > lower && orientation(hull[hull.size() - 2], hull.back(), *it) <= 0)
            hull.pop_back();
        hull.push_back(*it);
    }
    hull.pop_back();
    return hull;
}

bool solid_world_cover(const WorldStageOutputFrame& frame, const WorldCoverage& target)
{
    if (!target.entirely_in_depth)
        return false;
    for (const auto& draw : frame.draws) {
        if (draw.transparent || draw.layout_surface || !inverse_affine(draw.world) ||
            std::holds_alternative<WorldModelPrimitive>(draw.attachment) ||
            std::holds_alternative<StageText>(draw.attachment))
            continue;
        // A custom Material or a raster Visual need not be geometrically solid.
        if (const auto* visual = std::get_if<Visual>(&draw.attachment);
            visual && (visual->material || visual->source || visual->surface))
            continue;
        if (const auto* mesh = std::get_if<Mesh>(&draw.attachment);
            mesh && (mesh->material || mesh->texture || mesh->surface))
            continue;
        const auto blocker = world_coverage(frame, draw.world, draw.shape, 0);
        if (!blocker.entirely_in_depth ||
            blocker.max_depth + 1e-4f * std::max(1.f, target.min_depth) >= target.min_depth)
            continue;
        const auto hull = convex_hull(blocker.corners);
        if (hull.size() < 3)
            continue;
        bool covers = true;
        for (float x : {target.projected.left, target.projected.right})
            for (float y : {target.projected.top, target.projected.bottom})
                for (std::size_t i = 0; i < hull.size(); ++i)
                    covers &= orientation(hull[i], hull[(i + 1) % hull.size()], {x, y}) > 0;
        if (covers)
            return true;
    }
    return false;
}

std::optional<CoverageBounds> solid_canvas_bounds(const CanvasInputTarget& blocker)
{
    if (!blocker.region.admits_input || masked(blocker.region) || !valid_region(blocker.region) ||
        !blocker.region.polygon.empty())
        return std::nullopt;
    // Do not derive a solid interior from an axis-aligned bounding box of a
    // rotated/sheared shape, or from a cancelling pair of such transforms.
    if (blocker.view[1] != 0 || blocker.view[4] != 0 || blocker.world[1] != 0 ||
        blocker.world[4] != 0 || !inverse_affine(blocker.view) || !inverse_affine(blocker.world) ||
        !invertible_canvas_projection(blocker.world))
        return std::nullopt;
    const auto b = canvas_bounds(blocker, false);
    const auto margin =
        16 * std::numeric_limits<float>::epsilon() *
        std::max({1.f, std::abs(b.left), std::abs(b.right), std::abs(b.top), std::abs(b.bottom),
                  std::abs(blocker.view[12]), std::abs(blocker.view[13])});
    const CoverageBounds interior{b.left + margin, b.top + margin, b.right - margin,
                                  b.bottom - margin};
    return interior.empty() ? std::nullopt : std::optional{interior};
}

bool solid_canvas_cover(const CanvasStageOutputFrame& frame, const CanvasInputTarget& target,
                        CoverageBounds effective, const std::vector<CoverageBounds>& overlays)
{
    auto ranked = overlays;
    auto exact_hits = overlays;
    for (const auto& blocker : frame.regions) {
        if (&blocker == &target || blocker.region.target == target.region.target)
            continue;
        const auto solid = solid_canvas_bounds(blocker);
        if (!solid)
            continue;
        exact_hits.push_back(*solid);
        const auto priority = cross_owner_priority(blocker.region);
        const auto target_priority = cross_owner_priority(target.region);
        if (priority > target_priority || (priority == target_priority && &blocker < &target))
            ranked.push_back(*solid);
    }
    if (rectangles_cover(effective, ranked))
        return true;
    if (target.region.hit_tolerance_px == 0)
        return false;
    // Any exact hit outranks tolerance-only admission, independently of rank.
    // Use the target's entire exact envelope for the ranked proof; only its
    // complement may use lower-priority exact blockers.
    const auto exact = intersect(effective, canvas_bounds(target, false));
    if (exact.empty())
        return rectangles_cover(effective, exact_hits);
    if (!rectangles_cover(exact, ranked))
        return false;
    const std::array<CoverageBounds, 4> strips{
        {{effective.left, effective.top, exact.left, effective.bottom},
         {exact.right, effective.top, effective.right, effective.bottom},
         {exact.left, effective.top, exact.right, exact.top},
         {exact.left, exact.bottom, exact.right, effective.bottom}}};
    return std::ranges::all_of(strips,
                               [&](auto strip) { return rectangles_cover(strip, exact_hits); });
}

// Use the real picker, with only unavailable raster masks replaced by their
// analytic envelope. A winning mask witness is explicitly provisional.
void geometric_fallback(InputRegion& region)
{
    region.alpha_mask.reset();
    region.sample_visual_alpha = false;
    region.mask_mode = InputMaskMode::Alpha;
    region.mask_index.reset();
    region.highlight = compiled::NoHotspotHighlight{};
}

} // namespace

SpatialClickability evaluate_spatial_clickability(const StageSnapshot& snapshot,
                                                  std::span<const SpatialClickabilityFrame> frames,
                                                  const compiled::ResolvedHotspotTarget& target,
                                                  bool controller_dependent,
                                                  std::size_t candidate_budget)
{
    std::vector<SpatialClickabilityFrame> geometric(frames.begin(), frames.end());
    for (auto& frame : geometric)
        std::visit(
            [](auto& output) {
                for (auto& region : output.regions)
                    geometric_fallback(region.region);
            },
            frame);

    const auto witness = [&](Vec2 point) -> std::optional<SpatialClickability> {
        const auto result = pick_admitting_stage_stack(
            &snapshot, geometric.size(), point,
            [&](std::size_t index) {
                return std::visit(
                    [](const auto& output) {
                        return StageStackInputOutput{output.stage, output.viewport,
                                                     output.admits_input};
                    },
                    geometric[index]);
            },
            [&](std::size_t index) {
                return std::visit(
                    [&](const auto& output) {
                        if constexpr (std::is_same_v<std::decay_t<decltype(output)>,
                                                     CanvasStageOutputFrame>)
                            return pick_canvas_output(output, point);
                        else
                            return pick_world_output(output, point);
                    },
                    geometric[index]);
            });
        if (!result)
            return std::nullopt;
        return std::visit(
            [&](const auto& output) -> std::optional<SpatialClickability> {
                for (const auto& entry : output.regions)
                    if (entry.node == result->hit.node && entry.region.id == result->hit.region &&
                        matches(entry.region, target)) {
                        bool provisional = masked(entry.region);
                        if constexpr (std::is_same_v<std::decay_t<decltype(output)>,
                                                     CanvasStageOutputFrame>) {
                            for (const auto& sprite : output.sprites)
                                provisional |=
                                    sprite.node == entry.node && sprite.visual.material.has_value();
                        } else {
                            for (const auto& draw : output.draws)
                                if (draw.node == entry.node)
                                    provisional |= std::visit(
                                        [](const auto& a) {
                                            if constexpr (requires { a.material; })
                                                return a.material.has_value();
                                            return false;
                                        },
                                        draw.attachment);
                        }
                        return SpatialClickability{SpatialClickabilityVerdict::Verified, point,
                                                   provisional};
                    }
                return std::nullopt;
            },
            frames[result->output_index]);
    };

    std::vector<CoverageBounds> bands;
    for (const auto& frame : frames)
        std::visit(
            [&](const auto& output) {
                if (!output.admits_input)
                    return;
                bands.push_back(bounds(output.viewport));
                for (const auto& entry : output.regions) {
                    if constexpr (std::is_same_v<std::decay_t<decltype(output)>,
                                                 CanvasStageOutputFrame>)
                        bands.push_back(canvas_bounds(entry, true));
                    else
                        bands.push_back(world_coverage(output, entry.world, entry.region.shape,
                                                       entry.region.hit_tolerance_px)
                                            .projected);
                }
            },
            frame);

    bool unproven = false;
    bool has_eligible_target = false;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        auto found = std::visit(
            [&](const auto& output) -> std::optional<SpatialClickability> {
                if (!output.admits_input)
                    return std::nullopt;
                for (const auto& entry : output.regions) {
                    if (!entry.region.admits_input || !matches(entry.region, target))
                        continue;
                    has_eligible_target = true;
                    CoverageBounds effective;
                    bool covered = false;
                    std::vector<CoverageBounds> overlays;
                    for (std::size_t j = i + 1; j < frames.size(); ++j)
                        std::visit(
                            [&](const auto& higher) {
                                if (!higher.admits_input)
                                    return;
                                if (!stage_output_miss_passes(snapshot, higher.stage)) {
                                    overlays.push_back(bounds(higher.viewport));
                                } else if constexpr (std::is_same_v<std::decay_t<decltype(higher)>,
                                                                    CanvasStageOutputFrame>) {
                                    // An exact solid overlay hit consumes the lower output,
                                    // even for a Session overlay that otherwise passes misses.
                                    for (const auto& blocker : higher.regions)
                                        if (auto solid = solid_canvas_bounds(blocker))
                                            overlays.push_back(
                                                intersect(*solid, bounds(higher.viewport)));
                                }
                            },
                            frames[j]);
                    if constexpr (std::is_same_v<std::decay_t<decltype(output)>,
                                                 CanvasStageOutputFrame>) {
                        effective = intersect(canvas_bounds(entry, true), bounds(output.viewport));
                        covered = solid_canvas_cover(output, entry, effective, overlays);
                    } else {
                        const auto coverage = world_coverage(
                            output, entry.world, entry.region.shape, entry.region.hit_tolerance_px);
                        effective = coverage.projected;
                        // At a tolerance-only pointer a slanted plane's depth can
                        // extend outside the region's corner depth range.
                        covered = entry.region.hit_tolerance_px == 0 &&
                                  solid_world_cover(output, coverage);
                        covered |= rectangles_cover(effective, overlays);
                    }
                    if (effective.empty() || covered)
                        continue;
                    // A non-pass-through higher output excludes all lower input,
                    // independently of whether that output returns a hit.
                    for (std::size_t j = i + 1; j < frames.size(); ++j)
                        covered |= std::visit(
                            [&](const auto& higher) {
                                const auto b = bounds(higher.viewport);
                                return higher.admits_input &&
                                       !stage_output_miss_passes(snapshot, higher.stage) &&
                                       b.left <= effective.left && b.top <= effective.top &&
                                       b.right >= effective.right && b.bottom >= effective.bottom;
                            },
                            frames[j]);
                    if (covered)
                        continue;

                    unproven = true;
                    std::size_t remaining = candidate_budget;
                    const auto try_point = [&](Vec2 p) -> std::optional<SpatialClickability> {
                        if (remaining == 0)
                            return std::nullopt;
                        --remaining;
                        return witness(p);
                    };
                    if (auto hit = try_point(effective.center()))
                        return hit;
                    const auto try_clipped = [&](Vec2 p) {
                        return try_point({std::clamp(p.x, effective.left, effective.right),
                                          std::clamp(p.y, effective.top, effective.bottom)});
                    };
                    if constexpr (std::is_same_v<std::decay_t<decltype(output)>,
                                                 CanvasStageOutputFrame>) {
                        // Keep a share of the budget for sub-band and grid discovery.
                        const auto limit = candidate_budget / 4;
                        for (const auto p : canvas_region_candidates(entry)) {
                            if (candidate_budget - remaining >= limit)
                                break;
                            if (auto hit = try_clipped(p))
                                return hit;
                        }
                    } else {
                        const auto coverage = world_coverage(
                            output, entry.world, entry.region.shape, entry.region.hit_tolerance_px);
                        const auto hull = convex_hull(coverage.corners);
                        if (!hull.empty()) {
                            Vec2 center{};
                            for (auto p : hull) {
                                center.x += p.x / hull.size();
                                center.y += p.y / hull.size();
                            }
                            if (auto hit = try_clipped(center))
                                return hit;
                            for (std::size_t k = 0; k < hull.size() && remaining; ++k) {
                                const auto a = hull[k], b = hull[(k + 1) % hull.size()];
                                if (auto hit = try_clipped({std::lerp(a.x, center.x, .01f),
                                                            std::lerp(a.y, center.y, .01f)}))
                                    return hit;
                                if (auto hit = try_clipped(
                                        {std::lerp(std::midpoint(a.x, b.x), center.x, .01f),
                                         std::lerp(std::midpoint(a.y, b.y), center.y, .01f)}))
                                    return hit;
                            }
                        }
                    }
                    // Test boundary, eroded corners and edge midpoints (including
                    // the in-viewport reach of a region outside the viewport).
                    for (float x : {effective.left, effective.center().x, effective.right})
                        for (float y : {effective.top, effective.center().y, effective.bottom})
                            if (auto hit = try_point({x, y}))
                                return hit;
                    std::vector<float> xs{effective.left, effective.right};
                    std::vector<float> ys{effective.top, effective.bottom};
                    for (const auto& band : bands) {
                        if (intersect(band, effective).empty())
                            continue;
                        for (float x : {band.left, band.right})
                            if (x > effective.left && x < effective.right)
                                xs.push_back(x);
                        for (float y : {band.top, band.bottom})
                            if (y > effective.top && y < effective.bottom)
                                ys.push_back(y);
                    }
                    std::ranges::sort(xs);
                    xs.erase(std::unique(xs.begin(), xs.end()), xs.end());
                    std::ranges::sort(ys);
                    ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
                    for (std::size_t x = 1; x < xs.size() && remaining; ++x)
                        for (std::size_t y = 1; y < ys.size() && remaining; ++y)
                            if (auto hit = try_point({std::midpoint(xs[x - 1], xs[x]),
                                                      std::midpoint(ys[y - 1], ys[y])}))
                                return hit;
                    for (int y = 0; y < 15 && remaining; ++y)
                        for (int x = 0; x < 15 && remaining; ++x)
                            if (auto hit = try_point(
                                    {std::lerp(effective.left, effective.right, (x + .5f) / 15),
                                     std::lerp(effective.top, effective.bottom, (y + .5f) / 15)}))
                                return hit;
                }
                return std::nullopt;
            },
            frames[i]);
        if (found)
            return *found;
    }
    return {unproven || (!has_eligible_target && controller_dependent)
                ? SpatialClickabilityVerdict::Inconclusive
                : SpatialClickabilityVerdict::ProvenUnreachable,
            std::nullopt, false};
}

Result<SpatialClickability, Diagnostics>
canonical_spatial_clickability(const StageSnapshot& snapshot,
                               const compiled::ResolvedHotspotTarget& target, Size reference,
                               const StageEvaluationSamples& samples)
{
    const Rect viewport{0, 0, reference.width, reference.height};
    if (!valid_rectangle(viewport))
        return Result<SpatialClickability, Diagnostics>::failure(
            {Diagnostic{.code = "spatial.invalid_reference",
                        .message = "Invalid canonical reference resolution"}});
    auto neutral = samples;
    neutral.controllers.clear();
    std::vector<SpatialClickabilityFrame> frames;
    bool controller_dependent = false;
    for (const auto& output : snapshot.outputs) {
        const auto* view = std::get_if<ViewportOutput>(&output.target);
        if (!view || !view->visible || !view->admits_input)
            continue;
        const auto stage = std::ranges::find(snapshot.stages, output.stage, &MountedStage::key);
        if (stage == snapshot.stages.end())
            continue;
        // Controller uncertainty is scoped to the target's owning subtree or
        // its admitting camera, not unrelated Controllers elsewhere in the stack.
        std::set<StageOccurrenceId> controlled;
        std::set<StageOccurrenceId> target_nodes;
        for (const auto& node : stage->nodes) {
            if ((node.parent && controlled.contains(*node.parent)) ||
                std::ranges::any_of(node.attachments, [](const auto& attachment) {
                    return std::holds_alternative<StageControllerAttachment>(attachment);
                }))
                controlled.insert(node.occurrence);
            bool owns_target = (node.parent && target_nodes.contains(*node.parent)) ||
                               std::ranges::any_of(node.attachments, [&](const auto& attachment) {
                                   const auto* region = std::get_if<InputRegion>(&attachment);
                                   return region && matches(*region, target);
                               });
            if (const auto binding = snapshot.semantic_bindings.find(node.key);
                binding != snapshot.semantic_bindings.end()) {
                if (const auto* subject = std::get_if<compiled::InteractionSubject>(&target)) {
                    if (const auto* instance =
                            std::get_if<StageInteractableBinding>(&binding->second)) {
                        if (const auto* interactable =
                                std::get_if<compiled::InteractableInteractionSubject>(subject))
                            owns_target |= interactable->interactable == instance->interactable;
                        if (const auto* feature =
                                std::get_if<compiled::FeatureInteractionSubject>(subject))
                            if (const auto* owner =
                                    std::get_if<InteractableFeatureRef>(&feature->feature))
                                owns_target |= owner->interactable == instance->interactable;
                    } else if (const auto* actor =
                                   std::get_if<StageCharacterBinding>(&binding->second)) {
                        if (const auto* character =
                                std::get_if<compiled::CharacterInteractionSubject>(subject))
                            owns_target |= character->character == actor->character;
                    }
                }
            }
            if (owns_target) {
                target_nodes.insert(node.occurrence);
                controller_dependent |= controlled.contains(node.occurrence);
            }
        }
        controller_dependent |= !target_nodes.empty() && controlled.contains(output.camera);
        if (stage->space == StageSpace::Canvas2D) {
            auto frame =
                evaluate_canvas_output(*stage, output, viewport, snapshot.desired, neutral);
            if (!frame)
                return Result<SpatialClickability, Diagnostics>::failure(std::move(frame.error()));
            frames.emplace_back(std::move(frame).value());
        } else {
            auto frame = evaluate_world_output(*stage, output, viewport, snapshot.desired, neutral);
            if (!frame)
                return Result<SpatialClickability, Diagnostics>::failure(std::move(frame.error()));
            frames.emplace_back(std::move(frame).value());
        }
    }
    return Result<SpatialClickability, Diagnostics>::success(
        evaluate_spatial_clickability(snapshot, frames, target, controller_dependent));
}

} // namespace noveltea::core
