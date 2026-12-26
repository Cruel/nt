#pragma once
#ifndef NOVELTEA_CORE_DEFORMATION_SAMPLE_HPP
#define NOVELTEA_CORE_DEFORMATION_SAMPLE_HPP

#include <array>
#include <cstdint>

namespace noveltea::core {

// Up to four planar transforms at one moment, blended by one RGBA weight. Every slot displaces the
// same rest point: `x` and `y` hold (u, v, 1) coefficients per slot, as fractions of a y-down
// artwork rectangle. Weights of absent slots are ignored, and a sum above one is normalized.
// Without weights every slot in use has the full weight.
struct WeightedTransformSample {
    std::array<float, 4> slots{}; // One for each present slot, in RGBA order.
    std::array<std::array<float, 4>, 3> x{};
    std::array<std::array<float, 4>, 3> y{};
    bool mirrored = false; // Some slot turns the artwork over.
    bool operator==(const WeightedTransformSample&) const = default;
};

// A bend, wave or displacement map at one moment. An axis is a displacement whose x and y are
// fractions of a y-down artwork rectangle and whose z is in local units toward the front. A row
// holds (u, v, 1) coefficients.
struct CurveSample {
    enum class Kind : std::uint8_t {
        // rows: distance along the bend, -1 to 1 across the artwork, and distance sideways in the
        // same unit. Turning (row 0, row 1) by `angle` moves along axes 0 and 1.
        Bend,
        // sin(row 0) moves along axis 0.
        Wave,
        // rows: map UV. Axes: movement for the full signed red, green and blue.
        Map,
        // rows: local x and y offset from the ripple center. Axes 0 and 1 move radially in-plane
        // on Canvas; axis 2 moves toward the front on World planes. `angle` is 1 / radius,
        // `falloff` is 2 * pi / wavelength, and `phase` is the phase in radians.
        Ripple
    };
    Kind kind = Kind::Bend;
    std::array<std::array<float, 3>, 3> axes{};
    std::array<std::array<float, 3>, 2> rows{};
    float angle = 0;              // Radians at the farthest point, or 1 / radius for Ripple.
    float falloff = 1;            // Exponent of the distance, or 2 * pi / wavelength for Ripple.
    float phase = 0;              // Radians for Ripple.
    bool alpha_influence = false; // The map's alpha scales its own movement.
    bool operator==(const CurveSample&) const = default;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_DEFORMATION_SAMPLE_HPP
