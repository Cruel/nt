#include "noveltea/core/planar_movement.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <tuple>

namespace noveltea::core {
namespace {

using Point = PlanarPoint;

Point operator+(Point a, Point b) { return {a.x + b.x, a.y + b.y}; }
Point operator-(Point a, Point b) { return {a.x - b.x, a.y - b.y}; }
Point operator*(Point a, double s) { return {a.x * s, a.y * s}; }
double dot(Point a, Point b) { return a.x * b.x + a.y * b.y; }
double cross(Point a, Point b) { return a.x * b.y - a.y * b.x; }
// Not std::hypot, whose rounding differs between platforms and could change the work counted.
double length(Point a) { return std::sqrt(dot(a, a)); }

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

// Something the center of a recovered mover can rest on: a circle around a vertex, or an edge moved
// out by the resting distance, whose radius is 0.
struct Curve {
    Point a, b;
    double radius;
    double nearest; // To the origin.
    Box box;
};
struct Candidate {
    Point at;
    double distance;
};
// An edge with its resting distance as radius. Positions closer to the origin than `entry` are
// clear of it.
struct Obstacle {
    Edge edge;
    double entry;
};

// The nearest valid position lies nearest to the origin on one curve, or where two curves cross.
// Curves join the search in order of distance, so the first valid candidate is the answer.
struct RecoverySearch {
    std::span<const PlanarFootprint> footprints;
    std::span<const Box> boxes; // Beside `footprints`.
    const PlanarRecovery& recovery;
    std::size_t& work;
    double separation = 2 * recovery.tolerance;
    double rest = recovery.radius + separation;
    double tie = separation * 1e-3; // Also the rounding allowed in a clearance.
    std::vector<Obstacle> obstacles{};
    std::vector<Curve> curves{};
    std::vector<Candidate> queue{}; // A heap, nearest first.
    std::size_t admitted = 0;       // Curves taken up so far, moved to the front.
    std::size_t last_rejection = 0;
    double limit = 0;

    // Measured against an edge visit, so that the same work takes similar time in any scene. The
    // last also bounds the memory of the queue.
    static constexpr std::size_t clearance_work = 6, crossing_work = 8, candidate_work = 16;

    [[nodiscard]] bool spend(std::size_t amount) { return core::spend(work, amount); }

    static bool later(const Candidate& a, const Candidate& b)
    {
        return std::tie(a.distance, a.at.x, a.at.y) > std::tie(b.distance, b.at.x, b.at.y);
    }
    [[nodiscard]] bool preferred(Point a, Point b) const
    {
        return std::abs(a.x - b.x) > tie ? a.x < b.x : a.y < b.y - tie;
    }

    [[nodiscard]] bool push(Point at)
    {
        const double distance = length(at - recovery.origin);
        if (!(distance <= limit))
            return true;
        if (!spend(candidate_work))
            return false;
        queue.push_back({at, distance});
        std::ranges::push_heap(queue, later);
        return true;
    }

    void add_edge(const Edge& edge, bool left, bool right)
    {
        const auto origin = recovery.origin;
        const double reach = edge.radius + rest;
        obstacles.push_back(
            {{edge.a, edge.b, reach, edge.footprint},
             std::max(0.0, length(origin - closest(edge.a, edge.b, origin)) - reach)});
        for (const auto center : {edge.a, edge.b})
            curves.push_back({center,
                              center,
                              reach,
                              std::abs(length(origin - center) - reach),
                              {center - Point{reach, reach}, center + Point{reach, reach}}});
        const auto along = edge.b - edge.a;
        const double size = length(along);
        if (size == 0)
            return;
        const auto out = Point{-along.y, along.x} * (reach / size);
        const auto line = [&](Point a, Point b) {
            curves.push_back({a, b, 0, length(origin - closest(a, b, origin)), bounds(a, b)});
        };
        if (left)
            line(edge.a + out, edge.b + out);
        if (right)
            line(edge.a - out, edge.b - out);
    }

    [[nodiscard]] bool gather(const Box& window)
    {
        obstacles.clear();
        curves.clear();
        queue.clear();
        admitted = last_rejection = 0;
        bool contained = false;
        // The side of each containment polygon that faces its inside.
        std::vector<char> left(footprints.size());
        if (!spend(footprints.size()))
            return false;
        for (std::size_t i = 0; i < footprints.size(); ++i) {
            const auto& footprint = footprints[i];
            if (!boxes[i].touches(window, footprint.radius))
                continue;
            const auto count = edge_count(footprint);
            if (!spend(2 * count))
                return false;
            double area = 0;
            for (std::size_t k = 0; k < count && count > 1; ++k) {
                const auto edge = edge_at(footprint, k);
                area += cross(edge.a - footprint.points[0], edge.b - footprint.points[0]);
            }
            left[i] = area > 0;
            if (footprint.containment) {
                contained = true;
                continue;
            }
            for (std::size_t k = 0; k < count; ++k) {
                auto edge = edge_at(footprint, k);
                edge.footprint = i;
                if (bounds(edge.a, edge.b).touches(window, footprint.radius))
                    add_edge(edge, count == 1 || !left[i], count == 1 || left[i]);
            }
        }
        if (contained) {
            const auto boundary = planar_union_boundary(footprints, recovery.tolerance, window.low,
                                                        window.high, work);
            if (!boundary || !spend(boundary->size()))
                return false;
            for (const auto& piece : *boundary)
                add_edge({piece.a, piece.b, 0, piece.footprint}, left[piece.footprint],
                         !left[piece.footprint]);
        }
        if (!spend(2 * curves.size()))
            return false;
        const auto key = [](const Curve& c) {
            return std::tie(c.nearest, c.a.x, c.a.y, c.b.x, c.b.y, c.radius);
        };
        std::ranges::sort(curves, {}, key);
        const auto repeated = std::ranges::unique(curves, {}, key);
        curves.erase(repeated.begin(), repeated.end());
        std::ranges::stable_sort(obstacles, {}, &Obstacle::entry);
        return true;
    }

    [[nodiscard]] bool cross_lines(const Curve& a, const Curve& b)
    {
        const auto u = a.b - a.a, v = b.b - b.a;
        const double size_u = length(u), size_v = length(v), turn = cross(u, v);
        if (std::abs(turn) <= 1e-12 * size_u * size_v)
            return true; // The ends of overlapping lines touch circles.
        const double s = cross(b.a - a.a, v) / turn, t = cross(b.a - a.a, u) / turn;
        const auto on = [this](double at, double size) {
            return at * size >= -tie && (at - 1) * size <= tie;
        };
        return !on(s, size_u) || !on(t, size_v) || push(a.a + u * s);
    }
    [[nodiscard]] bool cross_circle(const Curve& line, const Curve& circle)
    {
        const double size = length(line.b - line.a);
        const auto along = (line.b - line.a) * (1 / size);
        const auto to_center = circle.a - line.a;
        const double middle = dot(to_center, along), away = cross(along, to_center);
        const auto half = half_chord(circle.radius, away);
        if (!half)
            return true;
        for (const double at : {middle - *half, middle + *half})
            if (at >= -tie && at <= size + tie && !push(line.a + along * at))
                return false;
        return true;
    }
    [[nodiscard]] bool cross_circles(const Curve& a, const Curve& b)
    {
        const auto between = b.a - a.a;
        const double distance = length(between);
        if (distance <= tie)
            return true;
        const auto along = between * (1 / distance);
        const double middle =
            (distance + (a.radius - b.radius) * (a.radius + b.radius) / distance) / 2;
        const auto half = half_chord(a.radius, middle);
        if (!half)
            return true;
        const auto base = a.a + along * middle;
        const auto side = Point{-along.y, along.x} * *half;
        return push(base + side) && push(base - side);
    }
    // Curves that only just touch may miss each other by rounding.
    [[nodiscard]] std::optional<double> half_chord(double radius, double away) const
    {
        const double squared = (radius - away) * (radius + away);
        if (squared < -2 * radius * tie * 1e-3)
            return std::nullopt;
        return std::sqrt(std::max(0.0, squared));
    }

    // Whether one solid polygon keeps movers off all of the curve. Overlapping obstacles hide most
    // of their outlines from each other.
    [[nodiscard]] std::optional<bool> buried(const Curve& curve)
    {
        const auto middle = (curve.a + curve.b) * .5;
        const double extent = curve.radius == 0 ? length(curve.b - curve.a) / 2 : curve.radius;
        if (!spend(footprints.size()))
            return std::nullopt;
        for (std::size_t i = 0; i < footprints.size(); ++i) {
            const auto& footprint = footprints[i];
            if (footprint.containment || footprint.points.size() < 3 ||
                !boxes[i].touches({middle, middle}, 0))
                continue;
            if (!spend(clearance_work * footprint.points.size()))
                return std::nullopt;
            if (planar_clearance(footprint, middle).distance + extent < rest - tie)
                return true;
        }
        return false;
    }

    // Queues what `curves[index]` adds to the curves before it.
    [[nodiscard]] bool admit(std::size_t index)
    {
        const auto origin = recovery.origin;
        const auto curve = curves[index];
        const auto hidden = buried(curve);
        if (!hidden)
            return false;
        if (*hidden)
            return true;
        if (!spend(admitted + 1))
            return false;
        if (curve.radius == 0) {
            if (!push(closest(curve.a, curve.b, origin)))
                return false;
        } else {
            const auto out = origin - curve.a;
            const double distance = length(out);
            if (distance > 0 && !push(curve.a + out * (curve.radius / distance)))
                return false;
            // From its center the whole circle ties.
            if (distance <= tie / 2 && !push(curve.a - Point{curve.radius, 0}))
                return false;
        }
        for (std::size_t i = 0; i < admitted; ++i) {
            const auto& other = curves[i];
            if (!curve.box.touches(other.box, tie))
                continue;
            if (!spend(crossing_work))
                return false;
            const bool queued = curve.radius == 0   ? other.radius == 0 ? cross_lines(curve, other)
                                                                        : cross_circle(curve, other)
                                  : other.radius == 0 ? cross_circle(other, curve)
                                                    : cross_circles(curve, other);
            if (!queued)
                return false;
        }
        curves[admitted++] = curve;
        return true;
    }

    // nullopt once the work runs out.
    [[nodiscard]] std::optional<bool> valid(const Candidate& candidate)
    {
        const auto at = candidate.at;
        const auto clear = [&](const Obstacle& obstacle) {
            const auto& edge = obstacle.edge;
            const auto away = at - closest(edge.a, edge.b, at);
            return dot(away, away) >= (edge.radius - tie) * (edge.radius - tie);
        };
        // Neighboring candidates tend to fail on the same edge.
        if (!spend(1 + footprints.size()))
            return std::nullopt;
        if (last_rejection < obstacles.size() && !clear(obstacles[last_rejection]))
            return false;
        for (std::size_t i = 0; i < obstacles.size(); ++i) {
            if (obstacles[i].entry > candidate.distance)
                break;
            if (!spend(1))
                return std::nullopt;
            if (!clear(obstacles[i])) {
                last_rejection = i;
                return false;
            }
        }
        // Clear of every outline, so only the side is left to decide.
        bool contained = false, inside = false;
        for (std::size_t i = 0; i < footprints.size(); ++i) {
            const auto& footprint = footprints[i];
            contained = contained || footprint.containment;
            if (footprint.points.size() < 3 || (footprint.containment && inside) ||
                !boxes[i].touches({at, at}, separation))
                continue;
            if (!spend(clearance_work * footprint.points.size()))
                return std::nullopt;
            const double distance = planar_clearance(footprint, at).distance;
            if (footprint.containment)
                inside = distance <= seam_width(recovery.tolerance, at);
            else if (distance < 0)
                return false;
        }
        if (contained && !inside)
            return false;
        // Movement has the last word on the position the caller will see.
        const auto start = planar_move_and_slide(footprints,
                                                 {.origin = rounded(at),
                                                  .delta = {},
                                                  .radius = recovery.radius,
                                                  .tolerance = recovery.tolerance},
                                                 work);
        if (!start)
            return std::nullopt;
        return !start->invalid_start;
    }

    static Point rounded(Point at)
    {
        // GCC 12 drops a plain round trip through float when it vectorizes the pair.
        const volatile float x = static_cast<float>(at.x), y = static_cast<float>(at.y);
        return {x, y};
    }

    [[nodiscard]] std::optional<PlanarRecoveryResult> run(const Box& window, double reach)
    {
        limit = reach;
        if (!gather(window))
            return std::nullopt;
        std::optional<Candidate> best;
        for (std::size_t next = 0;;) {
            while (next < curves.size() && curves[next].nearest <= limit &&
                   (queue.empty() || curves[next].nearest <= queue.front().distance))
                if (!admit(next++))
                    return std::nullopt;
            if (queue.empty() || queue.front().distance > limit)
                break;
            const auto candidate = queue.front();
            std::ranges::pop_heap(queue, later);
            queue.pop_back();
            if (best && !preferred(candidate.at, best->at))
                continue;
            const auto accepted = valid(candidate);
            if (!accepted)
                return std::nullopt;
            if (!*accepted)
                continue;
            if (!best)
                limit = std::min(limit, candidate.distance + tie);
            best = candidate;
        }
        PlanarRecoveryResult result;
        if (best)
            result.position = rounded(best->at);
        return result;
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
        const auto away = at - candidate;
        if (const double squared = dot(away, away); squared < nearest) {
            nearest = squared;
            point = candidate;
            direction = edge.b - edge.a;
        }
        const auto a = edge.a - at, b = edge.b - at;
        area += cross(a, b);
        if ((a.y > 0) != (b.y > 0) && a.x + (b.x - a.x) * (a.y / (a.y - b.y)) > 0)
            inside = !inside;
    }
    nearest = length(at - point);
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

std::optional<PlanarRecoveryResult>
planar_nearest_valid_position(std::span<const PlanarFootprint> footprints,
                              const PlanarRecovery& recovery, std::size_t& work)
{
    const auto start = planar_move_and_slide(footprints,
                                             {.origin = recovery.origin,
                                              .delta = {},
                                              .radius = recovery.radius,
                                              .tolerance = recovery.tolerance},
                                             work);
    if (!start)
        return std::nullopt;
    if (!start->invalid_start)
        return PlanarRecoveryResult{recovery.origin};

    std::vector<Box> boxes;
    boxes.reserve(footprints.size());
    std::optional<Box> everything;
    for (const auto& footprint : footprints) {
        if (!spend(work, footprint.points.size()))
            return std::nullopt;
        auto box = boxes.emplace_back(bounds(footprint.points));
        const Point grown{footprint.radius, footprint.radius};
        box = {box.low - grown, box.high + grown};
        everything = everything ? join(join(*everything, box.low), box.high) : box;
    }
    RecoverySearch search{footprints, boxes, recovery, work};
    // A generous range should cost no more than the surroundings that matter, so widen in steps.
    for (double reach = 4 * search.rest;; reach *= 4) {
        reach = std::min(reach, recovery.max_distance);
        const double extent = reach + search.rest + 8 * search.separation;
        const Box window{recovery.origin - Point{extent, extent},
                         recovery.origin + Point{extent, extent}};
        if (everything && window.low.x <= everything->low.x && window.low.y <= everything->low.y &&
            window.high.x >= everything->high.x && window.high.y >= everything->high.y)
            reach = recovery.max_distance;
        const auto found = search.run(window, reach);
        if (!found || found->position || reach >= recovery.max_distance)
            return found;
    }
}

} // namespace noveltea::core
