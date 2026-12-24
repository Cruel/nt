#pragma once

#include <array>

namespace noveltea::core {

// Up to four planar transforms at one moment, blended by one RGBA weight. Every slot displaces the
// same rest point: `x` and `y` hold (u, v, 1) coefficients per slot, as fractions of a y-down
// artwork rectangle. Weights of absent slots are ignored, and a sum above one is normalized.
struct WeightedTransformSample {
    std::array<float, 4> slots{}; // One for each present slot, in RGBA order.
    std::array<std::array<float, 4>, 3> x{};
    std::array<std::array<float, 4>, 3> y{};
    bool mirrored = false; // Some slot turns the artwork over.
    bool operator==(const WeightedTransformSample&) const = default;
};

} // namespace noveltea::core
