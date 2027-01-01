#include "noveltea/core/planar_movement.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace noveltea::core {
namespace {

using Point = PlanarPoint;

Point operator+(Point a, Point b) { return {a.x + b.x, a.y + b.y}; }
Point operator-(Point a, Point b) { return {a.x - b.x, a.y - b.y}; }
Point operator*(Point a, double s) { return {a.x * s, a.y * s}; }
double dot(Point a, Point b) { return a.x * b.x + a.y * b.y; }
double cross(Point a, Point b) { return a.x * b.y - a.y * b.x; }
double length(Point a) { return std::hypot(a.x, a.y); }

// Inward motion below this share of the speed is rounding.
constexpr double direction_slack = 1e-9;

// The outline of a footprint is made of these. Distance to one is convex along any line.
struct Edge {
    Point a, b;
    double radius;
    std::size_t footprint;
};

std::size_t edge_count(const PlanarFootprint& footprint)
{
    return footprint.points.size() > 2 ? footprint.points.size() : 1;
}
Edge edge_at(const PlanarFootprint& footprint, std::size_t index)
{
    const auto& points = footprint.points;
    return {points[index], points[(index + 1) % points.size()], footprint.radius, 0};
}

Point closest(Point a, Point b, Point at)
{
    const auto along = b - a;
    const double squared = dot(along, along);
    if (squared == 0)
        return a;
    return a + along * std::clamp(dot(at - a, along) / squared, 0.0, 1.0);
}

bool crosses(Point a, Point b, Point c, Point d)
{
    const auto opposite = [](double p, double q) { return (p > 0 && q < 0) || (p < 0 && q > 0); };
    return opposite(cross(b - a, c - a), cross(b - a, d - a)) &&
           opposite(cross(d - c, a - c), cross(d - c, b - c));
}

double segment_distance(Point a, Point b, const Edge& edge)
{
    return std::min({length(a - closest(edge.a, edge.b, a)), length(b - closest(edge.a, edge.b, b)),
                     length(edge.a - closest(a, b, edge.a)),
                     length(edge.b - closest(a, b, edge.b))});
}

struct Solver {
    const PlanarMove& move;
    std::size_t& work;
    std::vector<Edge> edges{};
    double separation = 2 * move.tolerance;
    // Depth ignored while skimming a surface, so that rounding never counts as a contact.
    double skim = separation * 1e-3;

    [[nodiscard]] bool spend(std::size_t amount)
    {
        if (amount > max_planar_work - std::min(work, max_planar_work))
            return false;
        work += amount;
        return true;
    }

    [[nodiscard]] double rest_distance(const Edge& edge) const
    {
        return edge.radius + move.radius + separation;
    }

    struct Gap {
        double distance = std::numeric_limits<double>::infinity();
        Point normal{};
    };
    [[nodiscard]] Gap smallest_gap(Point at) const
    {
        Gap smallest;
        for (const auto& edge : edges) {
            const auto away = at - closest(edge.a, edge.b, at);
            const double distance = length(away);
            if (distance > 0 && distance - edge.radius - move.radius < smallest.distance)
                smallest = {distance - edge.radius - move.radius, away * (1 / distance)};
        }
        return smallest;
    }

    // Restores the separation lost to rounding between calls. A step never crosses an outline or
    // brings the mover closer to anything than it already is.
    [[nodiscard]] bool settle(Point& position)
    {
        for (int round = 0; round < 4; ++round) {
            if (!spend(edges.size()))
                return false;
            const auto gap = smallest_gap(position);
            if (gap.distance >= move.tolerance)
                return true;
            bool moved = false;
            for (double step = separation - gap.distance; step > skim && !moved; step /= 2) {
                if (!spend(2 * edges.size()))
                    return false;
                const auto next = position + gap.normal * step;
                moved = smallest_gap(next).distance >= gap.distance - skim * 0.01 &&
                        std::ranges::none_of(edges, [&](const Edge& edge) {
                            return crosses(position, next, edge.a, edge.b);
                        });
                if (moved)
                    position = next;
            }
            if (!moved)
                return true;
        }
        return true;
    }

    // Share of `delta` that may be traveled before `edge` is reached, or nullopt for a clear path.
    [[nodiscard]] std::optional<double> reach(const Edge& edge, Point from, Point delta) const
    {
        // A mover that already rests closer than the separation may stay there, not go deeper.
        const double limit =
            std::min(rest_distance(edge), length(from - closest(edge.a, edge.b, from)));
        const auto to = from + delta;
        if (!crosses(from, to, edge.a, edge.b) &&
            segment_distance(from, to, edge) >= limit - std::min(skim, limit / 2))
            return std::nullopt;
        // Newton's method on a convex, falling distance approaches the contact from before it, so
        // stopping early is safe as well.
        double at = 0;
        for (int step = 0; step < 64; ++step) {
            const auto position = from + delta * at;
            const auto away = position - closest(edge.a, edge.b, position);
            const double distance = length(away);
            const double closing = -dot(delta, away);
            if (distance - limit <= skim * 0.01 || closing <= 0)
                break;
            at += (distance - limit) * distance / closing;
        }
        return std::min(at, 1.0);
    }
};

} // namespace

PlanarClearance planar_clearance(const PlanarFootprint& footprint, PlanarPoint at)
{
    double nearest = std::numeric_limits<double>::infinity();
    Point point{}, direction{};
    bool inside = false;
    double area = 0;
    for (std::size_t i = 0; i < edge_count(footprint); ++i) {
        const auto edge = edge_at(footprint, i);
        const auto candidate = closest(edge.a, edge.b, at);
        if (const double distance = length(at - candidate); distance < nearest) {
            nearest = distance;
            point = candidate;
            direction = edge.b - edge.a;
        }
        const auto a = edge.a - at, b = edge.b - at;
        area += cross(a, b);
        if ((a.y > 0) != (b.y > 0) && a.x + (b.x - a.x) * (a.y / (a.y - b.y)) > 0)
            inside = !inside;
    }
    if (footprint.points.size() < 3)
        inside = false;
    Point normal{1, 0};
    if (nearest > 0)
        normal = (at - point) * ((inside ? -1 : 1) / nearest);
    else if (const double size = length(direction); size > 0)
        normal = Point{direction.y, -direction.x} * ((area < 0 ? -1 : 1) / size);
    return {(inside ? -nearest : nearest) - footprint.radius, point + normal * footprint.radius,
            normal};
}

std::optional<PlanarMoveResult> planar_move_and_slide(std::span<const PlanarFootprint> footprints,
                                                      const PlanarMove& move, std::size_t& work)
{
    PlanarMoveResult result{.position = move.origin, .contacts = {}};
    Solver solver{move, work};
    // Callers keep positions in single precision.
    const double allowance =
        move.tolerance + std::numeric_limits<float>::epsilon() *
                             std::max(std::abs(move.origin.x), std::abs(move.origin.y));
    // Sliding never lengthens the path.
    const double reach = length(move.delta) + move.radius + 8 * solver.separation + 4 * allowance;
    for (std::size_t i = 0; i < footprints.size(); ++i) {
        const auto& footprint = footprints[i];
        const auto far = [&](Point low, Point high) {
            const double margin = reach + footprint.radius;
            return low.x > move.origin.x + margin || high.x < move.origin.x - margin ||
                   low.y > move.origin.y + margin || high.y < move.origin.y - margin;
        };
        const auto count = edge_count(footprint);
        if (!solver.spend(count))
            return std::nullopt;
        auto low = footprint.points.front(), high = low;
        for (const auto& point : footprint.points) {
            low = {std::min(low.x, point.x), std::min(low.y, point.y)};
            high = {std::max(high.x, point.x), std::max(high.y, point.y)};
        }
        if (far(low, high))
            continue;
        if (!solver.spend(count))
            return std::nullopt;
        // The center itself has to be outside, however small the mover is.
        if (planar_clearance(footprint, move.origin).distance <
            std::max(move.radius - allowance, solver.skim)) {
            result.invalid_start = true;
            return result;
        }
        for (std::size_t index = 0; index < count; ++index) {
            auto edge = edge_at(footprint, index);
            edge.footprint = i;
            if (!far({std::min(edge.a.x, edge.b.x), std::min(edge.a.y, edge.b.y)},
                     {std::max(edge.a.x, edge.b.x), std::max(edge.a.y, edge.b.y)}))
                solver.edges.push_back(edge);
        }
    }

    auto remaining = move.delta;
    if (length(remaining) == 0)
        return result;
    auto& position = result.position;
    if (!solver.settle(position))
        return std::nullopt;

    double traveled = 0;
    std::vector<const Edge*> met;
    for (unsigned slide = 0; slide < move.max_slides; ++slide) {
        if (!solver.spend(solver.edges.size()))
            return std::nullopt;
        const double distance = length(remaining);
        const double tie = solver.skim / distance;
        const Edge* hit = nullptr;
        double hit_at = 1, stop = 1;
        for (const auto& edge : solver.edges)
            if (const auto at = solver.reach(edge, position, remaining)) {
                stop = std::min(stop, *at);
                if (!hit || *at < hit_at - tie) {
                    hit = &edge;
                    hit_at = *at;
                }
            }
        position = position + remaining * stop;
        traveled += distance * stop;
        if (!hit)
            break;

        const auto core = closest(hit->a, hit->b, position);
        const auto normal = (position - core) * (1 / length(position - core));
        result.contacts.push_back({hit->footprint, core + normal * hit->radius, normal, traveled});
        const auto left = remaining * (1 - stop);
        remaining = left - normal * std::min(0.0, dot(left, normal));
        const double speed = length(remaining);
        // Two walls that both push back form a corner. Turning around is not sliding.
        const bool cornered = std::ranges::any_of(met, [&](const Edge* edge) {
            const auto away = position - closest(edge->a, edge->b, position);
            return length(away) <= solver.rest_distance(*edge) + 2 * solver.skim &&
                   dot(remaining, away) < -direction_slack * speed * length(away);
        });
        if (cornered || speed <= direction_slack * distance || dot(remaining, move.delta) <= 0)
            break;
        met.push_back(hit);
    }
    return result;
}

} // namespace noveltea::core
