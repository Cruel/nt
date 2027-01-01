#include "noveltea/core/spatial_collider.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <span>

namespace noveltea::core {
namespace {

// Relative slack for the float error of a composed ancestor chain.
constexpr double basis_tolerance = 1e-4;
constexpr double infinity = std::numeric_limits<double>::infinity();

struct Vec3d {
    double x = 0, y = 0, z = 0;
};
struct Vec2d {
    double x = 0, y = 0;
};

Vec3d operator+(Vec3d a, Vec3d b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3d operator-(Vec3d a, Vec3d b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3d operator*(Vec3d a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot(Vec3d a, Vec3d b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double length(Vec3d a) { return std::sqrt(dot(a, a)); }
Vec3d cross(Vec3d a, Vec3d b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Vec2d operator-(Vec2d a, Vec2d b) { return {a.x - b.x, a.y - b.y}; }
double cross(Vec2d a, Vec2d b) { return a.x * b.y - a.y * b.x; }
double dot(Vec2d a, Vec2d b) { return a.x * b.x + a.y * b.y; }
Vec3d wide(Vec3 v) { return {v.x, v.y, v.z}; }
Vec2d wide(Vec2 v) { return {v.x, v.y}; }
Vec2d wide(Vec2d v) { return v; }
bool finite(Vec3d v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

bool coordinate(double value)
{
    return std::isfinite(value) && std::abs(value) <= max_collider_coordinate;
}
bool extent(double value) { return value > 0 && coordinate(value); }

// Whether p, known to be collinear with a-b, lies on the closed segment.
bool within(Vec2d a, Vec2d b, Vec2d p)
{
    return p.x >= std::min(a.x, b.x) && p.x <= std::max(a.x, b.x) && p.y >= std::min(a.y, b.y) &&
           p.y <= std::max(a.y, b.y);
}

bool segments_touch(Vec2d a, Vec2d b, Vec2d c, Vec2d d)
{
    const auto side = [](double v) { return (v > 0) - (v < 0); };
    const int abc = side(cross(b - a, c - a)), abd = side(cross(b - a, d - a));
    const int cda = side(cross(d - c, a - c)), cdb = side(cross(d - c, b - c));
    if (abc * abd < 0 && cda * cdb < 0)
        return true;
    return (abc == 0 && within(a, b, c)) || (abd == 0 && within(a, b, d)) ||
           (cda == 0 && within(c, d, a)) || (cdb == 0 && within(c, d, b));
}

double twice_area(std::span<const Vec2> points)
{
    double area = 0;
    const auto origin = wide(points.front());
    for (std::size_t i = 1; i + 1 < points.size(); ++i)
        area += cross(wide(points[i]) - origin, wide(points[i + 1]) - origin);
    return area;
}

std::optional<std::string> polygon_problem(std::span<const Vec2> points)
{
    const auto n = points.size();
    if (n < 3 || n > max_collider_polygon_vertices)
        return "A Collider polygon needs 3 to 128 points.";
    for (const auto& point : points)
        if (!coordinate(point.x) || !coordinate(point.y))
            return "Collider polygon points must be finite and within ±1048576.";
    for (std::size_t i = 0; i < n; ++i)
        if (points[i] == points[(i + 1) % n])
            return "Collider polygon edges need two different points.";
    for (std::size_t i = 0; i < n; ++i) {
        const auto a = wide(points[i]), b = wide(points[(i + 1) % n]);
        // Neighbours share one point, so only a fold back along the edge overlaps.
        const auto next = wide(points[(i + 2) % n]);
        if (cross(b - a, next - b) == 0 && dot(b - a, next - b) < 0)
            return "A Collider polygon must not intersect itself.";
        for (std::size_t j = i + 2; j < n; ++j)
            if ((j + 1) % n != i &&
                segments_touch(a, b, wide(points[j]), wide(points[(j + 1) % n])))
                return "A Collider polygon must not intersect itself.";
    }
    if (twice_area(points) == 0)
        return "A Collider polygon needs a nonzero area.";
    return std::nullopt;
}

// Columns of the evaluated linear part, and the inverse used to bring rays into shape space.
struct Basis {
    Vec3d x, y, z, translation;
    Vec3d row_x, row_y, row_z; // Rows of the inverse, which are also the normal basis.

    [[nodiscard]] Vec3d to_local(Vec3d v) const
    {
        return {dot(row_x, v), dot(row_y, v), dot(row_z, v)};
    }
    [[nodiscard]] Vec3d normal_to_world(Vec3d n) const
    {
        const auto world = row_x * n.x + row_y * n.y + row_z * n.z;
        return world * (1 / length(world));
    }
};

std::optional<Basis> compatible_basis(ColliderShapeKind kind, ColliderSpace space, const Mat4& m)
{
    Basis b{.x = {m[0], m[1], m[2]},
            .y = {m[4], m[5], m[6]},
            .z = {m[8], m[9], m[10]},
            .translation = {m[12], m[13], m[14]},
            .row_x = {},
            .row_y = {},
            .row_z = {}};
    if (!finite(b.x) || !finite(b.y) || !finite(b.z) || !finite(b.translation))
        return std::nullopt;
    if (space == ColliderSpace::Canvas) {
        const double flat = basis_tolerance * std::min(length(b.x), length(b.y));
        if (std::abs(b.x.z) > flat || std::abs(b.y.z) > flat)
            return std::nullopt;
        // Canvas geometry ignores depth, including the Node's Z position and scale.
        b.x.z = b.y.z = b.translation.z = 0;
        b.z = {0, 0, 1};
    }
    const double lx = length(b.x), ly = length(b.y), lz = length(b.z);
    const auto perpendicular = [](Vec3d a, double la, Vec3d c, double lc) {
        return std::abs(dot(a, c)) <= basis_tolerance * la * lc;
    };
    const auto equal = [](double a, double c) {
        return std::abs(a - c) <= basis_tolerance * std::max(a, c);
    };
    const bool xy = perpendicular(b.x, lx, b.y, ly), yz = perpendicular(b.y, ly, b.z, lz),
               xz = perpendicular(b.x, lx, b.z, lz);
    const bool canvas = space == ColliderSpace::Canvas;
    bool valid = false;
    switch (kind) {
    case ColliderShapeKind::Rectangle:
    case ColliderShapeKind::Box:
        valid = xy && yz && xz;
        break;
    case ColliderShapeKind::Circle:
    case ColliderShapeKind::Sphere:
    case ColliderShapeKind::Capsule:
        valid = xy && yz && xz && equal(lx, ly) && (canvas || equal(lx, lz));
        break;
    case ColliderShapeKind::Cylinder:
        valid = xy && yz && xz && equal(lx, lz);
        break;
    case ColliderShapeKind::Polygon:
        valid = canvas || (xy && yz);
        break;
    }
    const auto yz_cross = cross(b.y, b.z);
    const double determinant = dot(b.x, yz_cross);
    if (!valid || !std::isfinite(determinant) || !(std::abs(determinant) > 1e-12 * lx * ly * lz))
        return std::nullopt;
    b.row_x = yz_cross * (1 / determinant);
    b.row_y = cross(b.z, b.x) * (1 / determinant);
    b.row_z = cross(b.x, b.y) * (1 / determinant);
    return finite(b.row_x) && finite(b.row_y) && finite(b.row_z) ? std::optional{b} : std::nullopt;
}

// Where a line is inside a convex volume. `normal` belongs to the entry.
struct Span {
    double enter = -infinity;
    double leave = infinity;
    Vec3d normal{};
    [[nodiscard]] bool empty() const { return !(enter <= leave); }
};
constexpr Span no_span{infinity, -infinity, {}};

Span slab(double origin, double direction, double minimum, double maximum, Vec3d axis)
{
    if (direction == 0)
        return origin >= minimum && origin <= maximum ? Span{} : no_span;
    const double a = (minimum - origin) / direction, b = (maximum - origin) / direction;
    return {std::min(a, b), std::max(a, b), axis * (direction > 0 ? -1.0 : 1.0)};
}

Span intersect(const Span& a, const Span& b)
{
    return {std::max(a.enter, b.enter), std::min(a.leave, b.leave),
            a.enter >= b.enter ? a.normal : b.normal};
}

Span box_span(Vec3d origin, Vec3d direction, Vec3d half)
{
    return intersect(intersect(slab(origin.x, direction.x, -half.x, half.x, {1, 0, 0}),
                               slab(origin.y, direction.y, -half.y, half.y, {0, 1, 0})),
                     slab(origin.z, direction.z, -half.z, half.z, {0, 0, 1}));
}

// A sphere, or an infinite Y cylinder when `radial` drops the Y axis.
Span round_span(Vec3d origin, Vec3d direction, double radius, bool radial)
{
    if (radial)
        origin.y = direction.y = 0;
    const double a = dot(direction, direction);
    if (a == 0)
        return dot(origin, origin) <= radius * radius ? Span{} : no_span;
    // Measure from the closest approach, which keeps precision for distant origins.
    const double middle = -dot(origin, direction) / a;
    const auto nearest = origin + direction * middle;
    const double remaining = radius * radius - dot(nearest, nearest);
    if (remaining < 0)
        return no_span;
    const double half = std::sqrt(remaining / a);
    return {middle - half, middle + half, origin + direction * (middle - half)};
}

Span capsule_span(Vec3d origin, Vec3d direction, double radius, double height)
{
    const double half = std::max(0.0, height / 2 - radius);
    Span result = no_span;
    const auto join = [&](const Span& part) {
        if (part.empty())
            return;
        result.enter = std::min(result.enter, part.enter);
        result.leave = std::max(result.leave, part.leave);
    };
    join(round_span(origin - Vec3d{0, half, 0}, direction, radius, false));
    join(round_span(origin + Vec3d{0, half, 0}, direction, radius, false));
    if (half > 0)
        join(intersect(round_span(origin, direction, radius, true),
                       slab(origin.y, direction.y, -half, half, {0, 1, 0})));
    if (!result.empty() && std::isfinite(result.enter)) {
        const auto point = origin + direction * result.enter;
        result.normal = point - Vec3d{0, std::clamp(point.y, -half, half), 0};
    }
    return result;
}

struct LocalHit {
    double distance;
    std::optional<Vec3d> normal; // Absent for a ray that starts inside.
};

std::optional<LocalHit> filled_hit(const Span& span, double maximum)
{
    if (span.empty() || span.leave <= 0 || span.enter > maximum)
        return std::nullopt;
    if (span.enter < 0)
        return LocalHit{0, std::nullopt};
    return LocalHit{span.enter, span.normal};
}

enum class Side {
    Outside,
    Inside,
    Boundary
};
template<class Point> Side polygon_side(std::span<const Point> points, Vec2d p)
{
    bool inside = false;
    for (std::size_t i = 0, j = points.size() - 1; i < points.size(); j = i++) {
        const auto a = wide(points[j]), b = wide(points[i]);
        const auto edge = b - a, to = p - a;
        const double squared = dot(edge, edge);
        const double along = dot(to, edge) / squared;
        const double offset = cross(edge, to);
        if (along >= 0 && along <= 1 && offset * offset <= 1e-18 * squared * squared)
            return Side::Boundary;
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x)
            inside = !inside;
    }
    return inside ? Side::Inside : Side::Outside;
}

// The ray is in the polygon plane plus an extrusion axis: {u, v} and w.
std::optional<LocalHit> polygon_hit(std::span<const Vec2> points, Vec2d origin, Vec2d direction,
                                    const Span& slab_span, bool boundary, double maximum)
{
    if (slab_span.empty())
        return std::nullopt;
    const auto finish = [&](double enter, double leave,
                            const auto& edge_normal) -> std::optional<LocalHit> {
        const bool from_slab = slab_span.enter > enter;
        const double first = std::max(enter, slab_span.enter);
        const double last = std::min(leave, slab_span.leave);
        if (first > last)
            return std::nullopt;
        if (!boundary)
            return filled_hit({first, last, from_slab ? slab_span.normal : edge_normal(first)},
                              maximum);
        // Leaving through a face: the normal is turned against the ray by the caller.
        const bool entering = first > 0;
        const double distance = entering ? first : last;
        if (distance < 0 || distance > maximum || !std::isfinite(distance))
            return std::nullopt;
        const bool on_slab = entering ? from_slab : slab_span.leave < leave;
        return LocalHit{distance, on_slab ? slab_span.normal : edge_normal(distance)};
    };
    if (direction.x == 0 && direction.y == 0) {
        if (polygon_side<Vec2>(points, origin) == Side::Outside)
            return std::nullopt;
        return finish(-infinity, infinity, [](double) { return Vec3d{}; });
    }

    // Between neighbouring crossings the ray is entirely inside or outside, so a midpoint
    // decides each stretch and no vertex needs a special case.
    std::array<double, max_collider_polygon_vertices * 2> crossings;
    std::size_t count = 0;
    const double squared = dot(direction, direction);
    for (std::size_t i = 0; i < points.size(); ++i) {
        const auto a = wide(points[i]);
        const auto edge = wide(points[(i + 1) % points.size()]) - a;
        const auto to = a - origin;
        const double denominator = cross(direction, edge);
        if (denominator == 0) {
            if (cross(to, direction) == 0) {
                crossings[count++] = dot(to, direction) / squared;
                crossings[count++] = dot(to, direction) / squared + dot(edge, direction) / squared;
            }
            continue;
        }
        const double along = cross(to, direction) / denominator;
        if (along >= -1e-9 && along <= 1 + 1e-9)
            crossings[count++] = cross(to, edge) / denominator;
    }
    std::sort(crossings.begin(), crossings.begin() + static_cast<std::ptrdiff_t>(count));

    const double winding = twice_area(points) > 0 ? 1 : -1;
    const auto edge_normal = [&](double at) {
        // At a shared vertex choose the edge that faces the ray most directly.
        Vec3d best{};
        double most = -1;
        const Vec2d p{origin.x + direction.x * at, origin.y + direction.y * at};
        double closest = infinity;
        for (int pass = 0; pass < 2; ++pass)
            for (std::size_t i = 0; i < points.size(); ++i) {
                const auto a = wide(points[i]);
                const auto edge = wide(points[(i + 1) % points.size()]) - a;
                const double size = std::sqrt(dot(edge, edge));
                const double along = std::clamp(dot(p - a, edge) / (size * size), 0.0, 1.0);
                const Vec2d gap{p.x - a.x - edge.x * along, p.y - a.y - edge.y * along};
                const double distance = std::sqrt(dot(gap, gap));
                if (pass == 0) {
                    closest = std::min(closest, distance);
                    continue;
                }
                const Vec2d normal{edge.y / size * winding, -edge.x / size * winding};
                const double facing = std::abs(dot(normal, direction));
                if (distance <= closest + 1e-9 * (1 + std::abs(p.x) + std::abs(p.y)) &&
                    facing > most) {
                    most = facing;
                    best = {normal.x, 0, normal.y};
                }
            }
        return best;
    };

    std::optional<double> start;
    for (std::size_t i = 0; i < count; ++i) {
        const bool last = i + 1 == count;
        bool inside = false;
        if (!last) {
            // Edges that share a vertex cross there together, apart from rounding.
            if (crossings[i + 1] - crossings[i] <= 1e-9 * (1 + std::abs(crossings[i])))
                continue;
            const double middle = (crossings[i] + crossings[i + 1]) / 2;
            inside = polygon_side<Vec2>(points, {origin.x + direction.x * middle,
                                                 origin.y + direction.y * middle}) != Side::Outside;
        }
        if (inside) {
            if (!start)
                start = crossings[i];
        } else if (start) {
            if (auto hit = finish(*start, crossings[i], edge_normal))
                return hit;
            start.reset();
        }
    }
    return std::nullopt;
}

// Overlap geometry is measured from the volume's center, in Stage units.

ColliderHit closest_hit(Vec3d center, Vec3d offset, Vec3d normal, double distance)
{
    const auto point = center + offset;
    return {{float(point.x), float(point.y), float(point.z)},
            {float(normal.x), float(normal.y), float(normal.z)},
            distance};
}

// A capsule around the segment a-b. Equal ends make a sphere.
ColliderHit closest_round(Vec3d center, Vec3d a, Vec3d b, double radius, Vec3d side)
{
    const auto axis = b - a;
    const double squared = dot(axis, axis);
    const double along = squared > 0 ? std::clamp(-dot(a, axis) / squared, 0.0, 1.0) : 0;
    const auto nearest = a + axis * along;
    const double distance = length(nearest);
    const auto normal = distance > 0 ? nearest * (-1 / distance) : side;
    if (distance <= radius)
        return closest_hit(center, {}, normal, 0);
    return closest_hit(center, nearest + normal * radius, normal, distance - radius);
}

// Squared distance from the segment a-b to an origin-centered box.
double segment_box_distance(Vec3d a, Vec3d b, Vec3d half)
{
    const std::array from{a.x, a.y, a.z}, step{b.x - a.x, b.y - a.y, b.z - a.z},
        limit{half.x, half.y, half.z};
    std::array<double, 8> stops{0, 1};
    std::size_t count = 2;
    for (std::size_t i = 0; i < 3; ++i)
        for (const double face : {-limit[i], limit[i]})
            if (const double at = (face - from[i]) / step[i]; at > 0 && at < 1) {
                // Kept in order by hand: GCC 12 rejects std::sort on a partly filled array.
                std::size_t slot = count++;
                for (; stops[slot - 1] > at; --slot)
                    stops[slot] = stops[slot - 1];
                stops[slot] = at;
            }
    const auto squared = [&](double at) {
        double sum = 0;
        for (std::size_t i = 0; i < 3; ++i) {
            const double out = std::max(0.0, std::abs(from[i] + step[i] * at) - limit[i]);
            sum += out * out;
        }
        return sum;
    };
    // Between stops the distance is one parabola.
    double best = squared(0);
    for (std::size_t stop = 1; stop < count; ++stop) {
        const double middle = (stops[stop - 1] + stops[stop]) / 2;
        double slope = 0, curve = 0;
        for (std::size_t i = 0; i < 3; ++i) {
            const double at = from[i] + step[i] * middle;
            if (std::abs(at) <= limit[i])
                continue;
            slope += step[i] * ((at > 0 ? limit[i] : -limit[i]) - from[i]);
            curve += step[i] * step[i];
        }
        best = std::min(best, squared(stops[stop]));
        if (curve > 0)
            best = std::min(best, squared(std::clamp(slope / curve, stops[stop - 1], stops[stop])));
    }
    return best;
}

// A polygon or disk in the u-v plane, extruded along w. `u`, `v` and `w` are orthonormal.
struct Extrusion {
    Vec3d u, v, w;
    std::array<Vec2d, max_collider_polygon_vertices> storage{};
    std::size_t count = 0; // Zero for a disk.
    Vec2d disk{};
    double radius = 0;
    double low = -infinity, high = infinity;
    [[nodiscard]] std::span<const Vec2d> points() const { return {storage.data(), count}; }
};

Vec2d closest_on_edge(Vec2d a, Vec2d b)
{
    const auto edge = b - a;
    const double along = std::clamp(-dot(a, edge) / dot(edge, edge), 0.0, 1.0);
    return {a.x + edge.x * along, a.y + edge.y * along};
}

ColliderHit closest_extrusion(Vec3d center, const Extrusion& shape)
{
    Vec2d nearest{}, normal{1, 0};
    double gap = infinity; // To the outline, from either side.
    bool inside = false;
    if (shape.count == 0) {
        const double reach = std::sqrt(dot(shape.disk, shape.disk));
        if (reach > 0)
            normal = {-shape.disk.x / reach, -shape.disk.y / reach};
        nearest = {shape.disk.x + normal.x * shape.radius, shape.disk.y + normal.y * shape.radius};
        gap = std::abs(reach - shape.radius);
        inside = reach <= shape.radius;
    } else {
        const auto points = shape.points();
        double twice = 0;
        for (std::size_t i = 0; i < points.size(); ++i)
            twice += cross(points[i] - points[0], points[(i + 1) % points.size()] - points[0]);
        inside = polygon_side(points, {}) != Side::Outside;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const auto a = points[i], b = points[(i + 1) % points.size()];
            const auto at = closest_on_edge(a, b);
            const double distance = std::sqrt(dot(at, at));
            if (!(distance < gap))
                continue;
            gap = distance;
            nearest = at;
            const auto edge = b - a;
            const double out = (twice > 0 ? 1 : -1) / std::sqrt(dot(edge, edge));
            // The direction to the outline is exact at corners but vanishes on the outline.
            normal = distance > 1e-9 ? Vec2d{at.x / distance, at.y / distance}
                                     : Vec2d{edge.y * out, -edge.x * out};
            if (!inside && distance > 1e-9)
                normal = {-normal.x, -normal.y};
        }
    }
    const double level = std::clamp(0.0, shape.low, shape.high);
    if (inside && level == 0) {
        const double down = -shape.low, up = shape.high;
        auto out = shape.u * normal.x + shape.v * normal.y;
        if (std::min(down, up) < gap)
            out = shape.w * (up <= down ? 1.0 : -1.0);
        return closest_hit(center, {}, out, 0);
    }
    if (inside)
        nearest = {};
    const auto offset = shape.u * nearest.x + shape.v * nearest.y + shape.w * level;
    const double distance = length(offset);
    if (!(distance > 0))
        return closest_hit(center, {}, shape.u * normal.x + shape.v * normal.y, 0);
    return closest_hit(center, offset, offset * (-1 / distance), distance);
}

// The shadow on u-v of the part of the box within the extrusion's span. Exact for any tilt.
std::size_t box_section(const Extrusion& shape, Vec3d half, std::array<Vec2d, 64>& hull)
{
    std::array<Vec3d, 8> corners;
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const Vec3d corner{i & 1 ? half.x : -half.x, i & 2 ? half.y : -half.y,
                           i & 4 ? half.z : -half.z};
        corners[i] = {dot(corner, shape.u), dot(corner, shape.v), dot(corner, shape.w)};
    }
    std::array<Vec2d, 32> points;
    std::size_t count = 0;
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const auto& a = corners[i];
        if (a.z >= shape.low && a.z <= shape.high)
            points[count++] = {a.x, a.y};
        for (const std::size_t bit : {1u, 2u, 4u}) {
            if (i & bit)
                continue;
            const auto& b = corners[i | bit];
            for (const double level : {shape.low, shape.high})
                if (std::isfinite(level) && (a.z - level) * (b.z - level) < 0) {
                    const double at = (level - a.z) / (b.z - a.z);
                    points[count++] = {a.x + (b.x - a.x) * at, a.y + (b.y - a.y) * at};
                }
        }
    }
    const auto less = [](Vec2d a, Vec2d b) { return a.x < b.x || (a.x == b.x && a.y < b.y); };
    const auto begin = points.begin();
    std::sort(begin, begin + static_cast<std::ptrdiff_t>(count), less);
    count = static_cast<std::size_t>(
        std::unique(begin, begin + static_cast<std::ptrdiff_t>(count),
                    [](Vec2d a, Vec2d b) { return a.x == b.x && a.y == b.y; }) -
        begin);
    if (count < 3) {
        std::copy_n(begin, count, hull.begin());
        return count;
    }
    std::size_t size = 0;
    const auto add = [&](Vec2d point, std::size_t keep) {
        while (size >= keep + 2 &&
               cross(hull[size - 1] - hull[size - 2], point - hull[size - 2]) <= 0)
            --size;
        hull[size++] = point;
    };
    for (std::size_t i = 0; i < count; ++i)
        add(points[i], 0);
    const auto lower = size - 1;
    for (std::size_t i = count - 1; i-- > 0;)
        add(points[i], lower);
    return size - 1; // The last point repeats the first.
}

bool box_touches(const Extrusion& shape, Vec3d half)
{
    std::array<Vec2d, 64> storage;
    const std::span<const Vec2d> hull{storage.data(), box_section(shape, half, storage)};
    if (hull.empty())
        return false;
    if (shape.count == 0) {
        if (hull.size() >= 3 && polygon_side(hull, shape.disk) != Side::Outside)
            return true;
        for (std::size_t i = 0; i < hull.size(); ++i) {
            const auto a = hull[i] - shape.disk, b = hull[(i + 1) % hull.size()] - shape.disk;
            const auto at = hull.size() == 1 ? a : closest_on_edge(a, b);
            if (dot(at, at) <= shape.radius * shape.radius)
                return true;
        }
        return false;
    }
    const auto points = shape.points();
    for (const auto& point : hull)
        if (polygon_side(points, point) != Side::Outside)
            return true;
    if (hull.size() >= 3)
        for (const auto& point : points)
            if (polygon_side(hull, point) != Side::Outside)
                return true;
    for (std::size_t i = 0; i < hull.size(); ++i)
        for (std::size_t j = 0; j < points.size(); ++j)
            if (segments_touch(hull[i], hull[(i + 1) % hull.size()], points[j],
                               points[(j + 1) % points.size()]))
                return true;
    return false;
}

Extrusion extrusion(const ColliderShape& shape, ColliderSpace space, const Basis& basis, Vec3d base)
{
    const bool canvas = space == ColliderSpace::Canvas;
    Extrusion result;
    if (canvas) {
        result.u = {1, 0, 0};
        result.v = {0, 1, 0};
        result.w = {0, 0, 1};
    } else {
        result.w = basis.y * (1 / length(basis.y));
        result.u = basis.x - result.w * dot(basis.x, result.w);
        result.u = result.u * (1 / length(result.u));
        result.v = cross(result.w, result.u);
    }
    const auto add = [&](double x, double y) {
        const auto point = base + basis.x * x + (canvas ? basis.y : basis.z) * y;
        result.storage[result.count++] = {dot(point, result.u), dot(point, result.v)};
    };
    const double level = dot(base, result.w), stretch = length(basis.y);
    const auto span = [&](double low, double high) {
        result.low = level + low * stretch;
        result.high = level + high * stretch;
    };
    if (shape.kind == ColliderShapeKind::Cylinder) {
        result.disk = {dot(base, result.u), dot(base, result.v)};
        result.radius = shape.radius * length(basis.x);
        span(-shape.height / 2.0, shape.height / 2.0);
    } else if (shape.kind == ColliderShapeKind::Polygon) {
        for (const auto& point : shape.points)
            add(point.x, point.y);
        if (shape.y_min)
            span(*shape.y_min, *shape.y_max);
    } else {
        const double x = shape.size.x / 2.0, y = (canvas ? shape.size.y : shape.size.z) / 2.0;
        add(-x, -y);
        add(x, -y);
        add(x, y);
        add(-x, y);
        if (!canvas)
            span(-shape.size.y / 2.0, shape.size.y / 2.0);
    }
    return result;
}

} // namespace

bool has_pitch_or_roll(const Quaternion& rotation) noexcept
{
    const double length =
        std::sqrt(double(rotation.x) * rotation.x + double(rotation.y) * rotation.y +
                  double(rotation.z) * rotation.z + double(rotation.w) * rotation.w);
    return !(std::abs(rotation.x) <= 1e-6 * length && std::abs(rotation.z) <= 1e-6 * length);
}

std::optional<std::string> collider_problem(const Collider& collider,
                                            std::optional<ColliderSpace> space)
{
    const auto& shape = collider.shape;
    const bool canvas_only =
        shape.kind == ColliderShapeKind::Rectangle || shape.kind == ColliderShapeKind::Circle;
    const bool world_only = shape.kind == ColliderShapeKind::Box ||
                            shape.kind == ColliderShapeKind::Sphere ||
                            shape.kind == ColliderShapeKind::Cylinder;
    if (collider.layers == 0)
        return "A Collider needs at least one layer.";
    if (collider.tag && collider.tag->empty())
        return "A Collider tag must not be empty.";
    if (collider.role > ColliderRole::Containment || shape.kind > ColliderShapeKind::Cylinder)
        return "Unknown Collider role or shape.";
    if (space == ColliderSpace::Canvas && world_only)
        return "This Collider shape requires a 3D World Stage.";
    if (space == ColliderSpace::World && canvas_only)
        return "This Collider shape requires a Canvas Stage.";
    if (collider.role == ColliderRole::Containment && shape.kind != ColliderShapeKind::Polygon)
        return "Only a polygon Collider can define containment.";
    if (!coordinate(shape.center.x) || !coordinate(shape.center.y) || !coordinate(shape.center.z))
        return "A Collider center must be finite and within ±1048576.";
    if ((canvas_only || space == ColliderSpace::Canvas) && shape.center.z != 0)
        return "A Canvas Collider center must have z = 0.";
    switch (shape.kind) {
    case ColliderShapeKind::Rectangle:
    case ColliderShapeKind::Box:
        if (!extent(shape.size.x) || !extent(shape.size.y) ||
            (shape.kind == ColliderShapeKind::Box && !extent(shape.size.z)))
            return "A Collider size must be positive.";
        break;
    case ColliderShapeKind::Circle:
    case ColliderShapeKind::Sphere:
        if (!extent(shape.radius))
            return "A Collider radius must be positive.";
        break;
    case ColliderShapeKind::Cylinder:
    case ColliderShapeKind::Capsule:
        if (!extent(shape.radius) || !extent(shape.height))
            return "A Collider radius and height must be positive.";
        if (shape.kind == ColliderShapeKind::Capsule &&
            double(shape.height) < 2 * double(shape.radius))
            return "A capsule height includes both caps, so it must be at least twice the radius.";
        break;
    case ColliderShapeKind::Polygon:
        if (shape.y_min.has_value() != shape.y_max.has_value())
            return "Set both yMin and yMax, or neither for an unbounded extrusion.";
        if (shape.y_min) {
            if (space == ColliderSpace::Canvas)
                return "Only a World polygon Collider has yMin and yMax.";
            if (!coordinate(*shape.y_min) || !coordinate(*shape.y_max) ||
                !(*shape.y_min < *shape.y_max))
                return "yMin must be below yMax.";
        }
        return polygon_problem(shape.points);
    }
    return std::nullopt;
}

ColliderQueryResult raycast_collider(const Collider& collider, ColliderSpace space,
                                     const Mat4& world, const ColliderRay& ray)
{
    const auto& shape = collider.shape;
    const auto basis = compatible_basis(shape.kind, space, world);
    if (!basis)
        return IncompatibleColliderTransform{};
    auto start = wide(ray.origin);
    const auto raw = wide(ray.direction);
    const double size = length(raw);
    if (!(size > 0) || !std::isfinite(size))
        return std::monostate{};
    const auto direction = raw * (1 / size);
    if (space == ColliderSpace::Canvas)
        start.z = 0;
    // The direction keeps its Stage length through the inverse, so local distances are Stage
    // distances under any scale or shear.
    const auto origin = basis->to_local(start - basis->translation) - wide(shape.center);
    const auto local = basis->to_local(direction);

    std::optional<LocalHit> hit;
    const double radius = shape.radius;
    switch (shape.kind) {
    case ColliderShapeKind::Rectangle:
        hit = filled_hit(box_span(origin, local, {shape.size.x / 2.0, shape.size.y / 2.0, 1}),
                         ray.maximum_distance);
        break;
    case ColliderShapeKind::Box:
        hit = filled_hit(
            box_span(origin, local, {shape.size.x / 2.0, shape.size.y / 2.0, shape.size.z / 2.0}),
            ray.maximum_distance);
        break;
    case ColliderShapeKind::Circle:
    case ColliderShapeKind::Sphere:
        hit = filled_hit(round_span(origin, local, radius, false), ray.maximum_distance);
        break;
    case ColliderShapeKind::Capsule:
        hit = filled_hit(capsule_span(origin, local, radius, shape.height), ray.maximum_distance);
        break;
    case ColliderShapeKind::Cylinder: {
        auto round = round_span(origin, local, radius, true);
        round.normal.y = 0;
        hit = filled_hit(intersect(round, slab(origin.y, local.y, -shape.height / 2.0,
                                               shape.height / 2.0, {0, 1, 0})),
                         ray.maximum_distance);
        break;
    }
    case ColliderShapeKind::Polygon: {
        const bool boundary = collider.role == ColliderRole::Containment;
        if (space == ColliderSpace::Canvas) {
            hit = polygon_hit(shape.points, {origin.x, origin.y}, {local.x, local.y}, Span{},
                              boundary, ray.maximum_distance);
            if (hit && hit->normal)
                hit->normal = Vec3d{hit->normal->x, hit->normal->z, 0};
        } else {
            const auto span = shape.y_min
                                  ? slab(origin.y, local.y, *shape.y_min, *shape.y_max, {0, 1, 0})
                                  : Span{};
            hit = polygon_hit(shape.points, {origin.x, origin.z}, {local.x, local.z}, span,
                              boundary, ray.maximum_distance);
        }
        break;
    }
    }
    if (!hit)
        return std::monostate{};
    auto normal = direction * -1.0;
    if (hit->normal && dot(*hit->normal, *hit->normal) > 0) {
        normal = basis->normal_to_world(*hit->normal);
        if (dot(normal, direction) > 0)
            normal = normal * -1.0;
    }
    const auto point = start + direction * hit->distance;
    return ColliderHit{{float(point.x), float(point.y), float(point.z)},
                       {float(normal.x), float(normal.y), float(normal.z)},
                       hit->distance};
}

ColliderQueryResult overlap_collider(const Collider& collider, ColliderSpace space,
                                     const Mat4& world, const ColliderVolume& volume)
{
    const auto& shape = collider.shape;
    const auto basis = compatible_basis(shape.kind, space, world);
    if (!basis)
        return IncompatibleColliderTransform{};
    auto center = wide(volume.center);
    if (space == ColliderSpace::Canvas)
        center.z = 0;
    const auto local = wide(shape.center);
    const auto base =
        basis->translation + basis->x * local.x + basis->y * local.y + basis->z * local.z - center;
    const auto half = wide(volume.size) * 0.5;
    const bool box = half.x > 0;
    const auto within_reach = [&](const ColliderHit& hit) {
        return hit.distance <= volume.radius ? ColliderQueryResult{hit} : std::monostate{};
    };
    if (shape.kind == ColliderShapeKind::Circle || shape.kind == ColliderShapeKind::Sphere ||
        shape.kind == ColliderShapeKind::Capsule) {
        const double radius = shape.radius * length(basis->x);
        const double reach = shape.kind == ColliderShapeKind::Capsule
                                 ? std::max(0.0, shape.height / 2.0 - shape.radius)
                                 : 0;
        const auto a = base - basis->y * reach, b = base + basis->y * reach;
        const auto hit = closest_round(center, a, b, radius, basis->x * (1 / length(basis->x)));
        if (!box)
            return within_reach(hit);
        return segment_box_distance(a, b, half) <= radius * radius ? ColliderQueryResult{hit}
                                                                   : std::monostate{};
    }
    const auto extruded = extrusion(shape, space, *basis, base);
    if (box && !box_touches(extruded, half))
        return std::monostate{};
    const auto hit = closest_extrusion(center, extruded);
    return box ? ColliderQueryResult{hit} : within_reach(hit);
}

ColliderFootprintResult collider_footprint(const Collider& collider, ColliderSpace space,
                                           const Mat4& world, VerticalSpan span, double elevation)
{
    const auto& shape = collider.shape;
    const auto basis = compatible_basis(shape.kind, space, world);
    if (!basis)
        return IncompatibleColliderTransform{};
    const bool canvas = space == ColliderSpace::Canvas;
    const auto center = basis->translation + basis->x * shape.center.x + basis->y * shape.center.y +
                        basis->z * shape.center.z;
    const auto flat = [canvas](Vec3d at) { return PlanarPoint{at.x, canvas ? at.y : at.z}; };
    const double stretch = length(basis->y);
    PlanarFootprint result;
    result.containment = collider.role == ColliderRole::Containment;
    result.radius = shape.radius * length(basis->x);

    // Vertical extent. Capsules and spheres also have a core without their rounded ends.
    double low = -infinity, high = infinity, core = 0;
    const bool rounded =
        shape.kind == ColliderShapeKind::Sphere || shape.kind == ColliderShapeKind::Capsule;
    if (shape.kind == ColliderShapeKind::Capsule)
        core = std::max(0.0, shape.height / 2.0 - shape.radius) * stretch;
    if (!canvas) {
        if (shape.kind != ColliderShapeKind::Sphere &&
            std::hypot(basis->y.x, basis->y.z) > basis_tolerance * stretch)
            return NonplanarCollider{};
        const auto extend = [&](double from, double to) {
            low = center.y + std::min(from, to);
            high = center.y + std::max(from, to);
        };
        if (rounded)
            extend(-core - result.radius, core + result.radius);
        else if (shape.kind == ColliderShapeKind::Cylinder)
            extend(-shape.height / 2.0 * stretch, shape.height / 2.0 * stretch);
        else if (shape.kind == ColliderShapeKind::Box)
            extend(-shape.size.y / 2.0 * stretch, shape.size.y / 2.0 * stretch);
        else if (shape.y_min)
            extend(*shape.y_min * basis->y.y, *shape.y_max * basis->y.y);

        if (result.containment) {
            if (low > span.low + world_seam_tolerance || high < span.high - world_seam_tolerance)
                return std::monostate{};
            low = span.low;
            high = span.high;
        }

        // Spans that only touch do not obstruct, and composed heights carry rounding.
        const double mover = span.high - span.low;
        const double thinnest = mover > 0 ? std::min(mover, high - low) : high - low;
        const double slack = std::min(world_seam_tolerance, thinnest / 4);
        if (!result.containment &&
            (mover > 0 ? std::min(high, span.high) - std::max(low, span.low) <= slack
                       : span.low - low <= slack || high - span.low <= slack))
            return std::monostate{};
        result.level = std::clamp(elevation, std::max(low, span.low), std::min(high, span.high));
        if (rounded) {
            const double nearest = std::clamp(center.y, span.low, span.high);
            const double beyond = std::max(0.0, std::abs(nearest - center.y) - core);
            result.radius =
                std::sqrt(std::max(0.0, result.radius * result.radius - beyond * beyond));
            // Anywhere along the core the section is the same.
            result.level = beyond > 0 ? nearest
                                      : std::clamp(elevation, std::max(center.y - core, span.low),
                                                   std::min(center.y + core, span.high));
        }
    }

    const auto across = canvas ? basis->y : basis->z;
    const auto add = [&](double x, double y) {
        result.points.push_back(flat(center + basis->x * x + across * y));
    };
    switch (shape.kind) {
    case ColliderShapeKind::Rectangle:
    case ColliderShapeKind::Box: {
        const double x = shape.size.x / 2.0, y = (canvas ? shape.size.y : shape.size.z) / 2.0;
        result.radius = 0;
        add(-x, -y);
        add(x, -y);
        add(x, y);
        add(-x, y);
        break;
    }
    case ColliderShapeKind::Polygon:
        result.radius = 0;
        for (const auto& point : shape.points)
            add(point.x, point.y);
        break;
    case ColliderShapeKind::Capsule:
        if (canvas && core > 0) {
            add(0, -core / stretch);
            add(0, core / stretch);
            break;
        }
        [[fallthrough]];
    case ColliderShapeKind::Circle:
    case ColliderShapeKind::Sphere:
    case ColliderShapeKind::Cylinder:
        add(0, 0);
        break;
    }
    return result;
}

} // namespace noveltea::core
