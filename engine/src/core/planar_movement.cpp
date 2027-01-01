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

bool spend(std::size_t& work, std::size_t amount)
{
    if (amount > max_planar_work - std::min(work, max_planar_work))
        return false;
    work += amount;
    return true;
}

struct Box {
    Point low, high;

    [[nodiscard]] bool touches(const Box& other, double margin) const
    {
        return low.x <= other.high.x + margin && high.x >= other.low.x - margin &&
               low.y <= other.high.y + margin && high.y >= other.low.y - margin;
    }
};
Box join(const Box& box, Point at)
{
    return {{std::min(box.low.x, at.x), std::min(box.low.y, at.y)},
            {std::max(box.high.x, at.x), std::max(box.high.y, at.y)}};
}
Box bounds(Point a, Point b) { return join({a, a}, b); }
Box bounds(std::span<const Point> points)
{
    Box box{points.front(), points.front()};
    for (const auto& point : points)
        box = join(box, point);
    return box;
}

// Widest slit that counts as closed: the tolerance, plus rounding of single-precision positions.
double seam_width(double tolerance, Point at)
{
    return tolerance + std::min(tolerance, std::numeric_limits<float>::epsilon() *
                                               std::max(std::abs(at.x), std::abs(at.y)));
}

struct Area {
    std::span<const Point> points;
    Box box;
    std::size_t footprint;
};
struct Stretch {
    double from, to;
};

// Adds the stretches of a line that lie inside `area`. The crossings always pair up, because a
// vertex on the line counts as being on one fixed side.
void cover(const Area& area, Point origin, Point direction, std::vector<double>& crossings,
           std::vector<Stretch>& covered)
{
    crossings.clear();
    auto previous = area.points.back() - origin;
    double previous_side = cross(direction, previous);
    for (const auto& point : area.points) {
        const auto next = point - origin;
        const double side = cross(direction, next);
        if ((side > 0) != (previous_side > 0)) {
            const double from = dot(direction, previous), to = dot(direction, next);
            crossings.push_back(from + (to - from) * (previous_side / (previous_side - side)));
        }
        previous = next;
        previous_side = side;
    }
    std::ranges::sort(crossings);
    for (std::size_t i = 0; i + 1 < crossings.size(); i += 2)
        covered.push_back({crossings[i], crossings[i + 1]});
}

// Slits that end at a junction of several areas leave specks of outline in the open. Specks near a
// wall stay, so that dropping one never opens a passage.
[[nodiscard]] bool drop_specks(std::vector<PlanarBoundary>& pieces, double tolerance,
                               std::size_t& work)
{
    const double size = 4 * tolerance, link = 2 * tolerance;
    enum class State {
        Unknown,
        Queued,
        Kept,
        Dropped
    };
    const auto is_short = [size](const PlanarBoundary& piece) {
        return length(piece.b - piece.a) <= size;
    };
    std::vector<State> states;
    std::vector<std::size_t> cluster;
    for (std::size_t first = 0; first < pieces.size(); ++first) {
        if (!is_short(pieces[first]))
            continue;
        if (states.empty())
            states.resize(pieces.size(), State::Unknown);
        if (states[first] != State::Unknown)
            continue;
        cluster.assign(1, first);
        states[first] = State::Queued;
        auto box = bounds(pieces[first].a, pieces[first].b);
        bool keep = false;
        for (std::size_t next = 0; next < cluster.size() && !keep; ++next) {
            if (!spend(work, pieces.size()))
                return false;
            const auto piece = pieces[cluster[next]];
            for (std::size_t other = 0; other < pieces.size() && !keep; ++other) {
                const auto& [a, b, footprint] = pieces[other];
                if (states[other] == State::Queued ||
                    segment_distance(a, b, {piece.a, piece.b, 0, 0}) > link)
                    continue;
                box = join(join(box, a), b);
                keep = states[other] == State::Kept ||
                       std::max(box.high.x - box.low.x, box.high.y - box.low.y) > size;
                if (!keep) {
                    states[other] = State::Queued;
                    cluster.push_back(other);
                }
            }
        }
        for (const auto index : cluster)
            states[index] = keep ? State::Kept : State::Dropped;
    }
    if (!states.empty()) {
        std::size_t index = 0;
        std::erase_if(pieces, [&](const auto&) { return states[index++] == State::Dropped; });
    }
    return true;
}

struct Solver {
    const PlanarMove& move;
    std::size_t& work;
    std::vector<Edge> edges{};
    double separation = 2 * move.tolerance;
    // Depth ignored while skimming a surface, so that rounding never counts as a contact.
    double skim = separation * 1e-3;

    [[nodiscard]] bool spend(std::size_t amount) { return core::spend(work, amount); }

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

std::optional<std::vector<PlanarBoundary>>
planar_union_boundary(std::span<const PlanarFootprint> footprints, double tolerance,
                      PlanarPoint low, PlanarPoint high, std::size_t& work)
{
    const Box window{low, high};
    // Dropping a speck depends on what lies around it.
    const double margin = 8 * tolerance;
    std::vector<Area> areas;
    for (std::size_t i = 0; i < footprints.size(); ++i) {
        const auto& points = footprints[i].points;
        if (!footprints[i].containment)
            continue;
        if (!spend(work, points.size()))
            return std::nullopt;
        if (const auto box = bounds(points); box.touches(window, margin))
            areas.push_back({points, box, i});
    }

    std::vector<PlanarBoundary> pieces;
    std::vector<double> crossings;
    std::vector<Stretch> covered;
    for (const auto& area : areas) {
        double size = 0;
        for (std::size_t i = 1; i + 1 < area.points.size(); ++i)
            size += cross(area.points[i] - area.points[0], area.points[i + 1] - area.points[0]);
        for (std::size_t i = 0; i < area.points.size(); ++i) {
            const auto a = area.points[i], b = area.points[(i + 1) % area.points.size()];
            const auto box = bounds(a, b);
            const double extent = length(b - a);
            if (extent == 0 || !box.touches(window, margin))
                continue;
            const auto along = (b - a) * (1 / extent);
            const auto outward = Point{along.y, -along.x} * (size < 0 ? -1 : 1);
            const double seam = std::max(seam_width(tolerance, a), seam_width(tolerance, b));
            // An edge is internal where another area continues right behind it, or begins within a
            // seam. The hair keeps walls that several areas share on the same side.
            const double hair = tolerance * 1e-3;
            covered.clear();
            if (!spend(work, areas.size()))
                return std::nullopt;
            for (const auto& other : areas) {
                if (!other.box.touches(box, seam))
                    continue;
                if (!spend(work, 2 * other.points.size()))
                    return std::nullopt;
                cover(other, a + outward * hair, along, crossings, covered);
                cover(other, a + outward * seam, along, crossings, covered);
            }
            std::ranges::sort(covered, {}, &Stretch::from);
            double from = 0;
            const auto keep = [&](double to) {
                if (to - from > hair)
                    pieces.push_back({a + along * from, a + along * to, area.footprint});
            };
            for (const auto& stretch : covered) {
                keep(std::min(stretch.from, extent));
                from = std::max(from, stretch.to);
            }
            keep(extent);
        }
    }
    if (!drop_specks(pieces, tolerance, work))
        return std::nullopt;
    return pieces;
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
    const Box window{move.origin - Point{reach, reach}, move.origin + Point{reach, reach}};
    // The center itself has to be clear, however small the mover is.
    const double clear = std::max(move.radius - allowance, solver.skim);
    const double seam = seam_width(move.tolerance, move.origin);
    bool contained = false;
    double outside = std::numeric_limits<double>::infinity(); // Distance to the containment union.
    for (std::size_t i = 0; i < footprints.size(); ++i) {
        const auto& footprint = footprints[i];
        contained = contained || footprint.containment;
        const auto count = edge_count(footprint);
        if (!solver.spend(count))
            return std::nullopt;
        if (!bounds(footprint.points).touches(window, footprint.radius))
            continue;
        if (!solver.spend(count))
            return std::nullopt;
        const double distance = planar_clearance(footprint, move.origin).distance;
        if (footprint.containment) {
            outside = std::min(outside, distance);
            continue;
        }
        if (distance < clear) {
            result.invalid_start = true;
            return result;
        }
        for (std::size_t index = 0; index < count; ++index) {
            auto edge = edge_at(footprint, index);
            edge.footprint = i;
            if (bounds(edge.a, edge.b).touches(window, footprint.radius))
                solver.edges.push_back(edge);
        }
    }
    if (contained) {
        result.invalid_start = outside > seam;
        if (result.invalid_start)
            return result;
        const auto boundary =
            planar_union_boundary(footprints, move.tolerance, window.low, window.high, work);
        if (!boundary || !solver.spend(boundary->size()))
            return std::nullopt;
        for (const auto& piece : *boundary) {
            const double distance = length(move.origin - closest(piece.a, piece.b, move.origin));
            // Between two areas the center may sit in a closed slit, but not behind a wall.
            result.invalid_start =
                result.invalid_start || distance < clear || (outside >= 0 && distance <= seam);
            solver.edges.push_back({piece.a, piece.b, 0, piece.footprint});
        }
        if (result.invalid_start)
            return result;
        std::ranges::stable_sort(solver.edges, {}, &Edge::footprint);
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
