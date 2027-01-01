#pragma once
#ifndef NOVELTEA_CORE_PLANAR_MOVEMENT_HPP
#define NOVELTEA_CORE_PLANAR_MOVEMENT_HPP

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace noveltea::core {

// Canvas XY, or World XZ with Z as y.
struct PlanarPoint {
    double x = 0, y = 0;
};

// One Collider as the mover meets it: a point, a segment or a filled simple polygon of either
// winding, grown by `radius`.
struct PlanarFootprint {
    std::vector<PlanarPoint> points;
    double radius = 0;
    double level = 0;         // World height at which contacts are reported.
    bool containment = false; // Keeps the mover inside. A polygon without `radius`.
};

struct PlanarClearance {
    double distance = 0; // From the outline, negative inside.
    PlanarPoint point;   // Closest point of the outline.
    PlanarPoint normal;  // Unit, out of the footprint.
};
[[nodiscard]] PlanarClearance planar_clearance(const PlanarFootprint& footprint, PlanarPoint at);

inline constexpr double world_seam_tolerance = 0.0001; // Meters.
inline constexpr double canvas_seam_tolerance = 0.01;  // Reference pixels.
inline constexpr unsigned default_movement_slides = 4;
inline constexpr unsigned max_movement_slides = 8;
// Counted in outline edges visited, with costlier steps weighted to match. Benchmarked in #1097:
// the worst searches reach it in 5 to 8 ms of optimized native or WASM code.
inline constexpr std::size_t max_planar_work = std::size_t{1} << 20;

struct PlanarBoundary {
    PlanarPoint a, b;
    std::size_t footprint = 0;
};
// The outline of the union of all containment footprints, in footprint order. Edges inside the
// union are gone, and so are slits up to `tolerance` wide and isolated specks up to four times
// that. Pieces meet only to within the tolerance, which no mover that keeps its separation fits
// through. Complete between `low` and `high`, give or take eight tolerances. Counts work like
// `planar_move_and_slide`.
[[nodiscard]] std::optional<std::vector<PlanarBoundary>>
planar_union_boundary(std::span<const PlanarFootprint> footprints, double tolerance,
                      PlanarPoint low, PlanarPoint high, std::size_t& work);

struct PlanarMove {
    PlanarPoint origin;
    PlanarPoint delta;
    double radius = 0;
    double tolerance = world_seam_tolerance; // Movers rest at twice this distance.
    unsigned max_slides = default_movement_slides;
};

struct PlanarContact {
    std::size_t footprint = 0;
    PlanarPoint point;
    PlanarPoint normal;  // From the footprint toward the mover.
    double distance = 0; // Traveled before this contact.
};

struct PlanarMoveResult {
    PlanarPoint position;
    std::vector<PlanarContact> contacts; // In the order met. Ties keep footprint order.
    bool invalid_start = false;
};

// Sweeps a circle and slides it along what it meets. With any containment footprint the mover has
// to start inside their union. Adds its work to `work` and returns nullopt once that would pass
// `max_planar_work`.
[[nodiscard]] std::optional<PlanarMoveResult>
planar_move_and_slide(std::span<const PlanarFootprint> footprints, const PlanarMove& move,
                      std::size_t& work);

inline constexpr double max_world_recovery_distance = 1'000;
inline constexpr double max_canvas_recovery_distance = 65'536;

struct PlanarRecovery {
    PlanarPoint origin;
    double radius = 0;
    double max_distance = 0;
    double tolerance = world_seam_tolerance;
};

struct PlanarRecoveryResult {
    std::optional<PlanarPoint> position; // Empty when nothing in range is valid.
};

// The origin when a mover may start there. Otherwise the nearest position in range, exact in single
// precision, that keeps the full separation and is a valid start. Distances within a thousandth of
// the separation tie, and the lowest x, then y, wins. Ignores whether a path leads there. Counts
// work like `planar_move_and_slide`, and never returns a position found by an unfinished search.
[[nodiscard]] std::optional<PlanarRecoveryResult>
planar_nearest_valid_position(std::span<const PlanarFootprint> footprints,
                              const PlanarRecovery& recovery, std::size_t& work);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_PLANAR_MOVEMENT_HPP
