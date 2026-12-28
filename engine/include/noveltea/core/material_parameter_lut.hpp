#pragma once
#ifndef NOVELTEA_CORE_MATERIAL_PARAMETER_LUT_HPP
#define NOVELTEA_CORE_MATERIAL_PARAMETER_LUT_HPP

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace noveltea::core {

inline constexpr std::size_t material_lut_max_stops = 16;
// Matches the exact-integer range of the other numeric Material parameters.
inline constexpr double material_curve_max_magnitude = 16'777'216.0;

// How a curve travels from its stop to the next one.
enum class MaterialCurveMode : std::uint8_t {
    Linear,
    Smooth
};

struct MaterialCurveStop {
    double t = 0.0;
    double value = 0.0;
    MaterialCurveMode mode = MaterialCurveMode::Linear;
    bool operator==(const MaterialCurveStop&) const = default;
};

struct MaterialGradientStop {
    double t = 0.0;
    // Straight-alpha sRGB color, like every authored color.
    std::array<double, 4> rgba{};
    bool operator==(const MaterialGradientStop&) const = default;
};

struct MaterialCurveValue {
    std::vector<MaterialCurveStop> stops;
    bool operator==(const MaterialCurveValue&) const = default;
};

struct MaterialGradientValue {
    std::vector<MaterialGradientStop> stops;
    bool operator==(const MaterialGradientValue&) const = default;
};

namespace detail {
template<typename Stops, typename ValidStop>
[[nodiscard]] bool valid_material_lut_stops(const Stops& stops, ValidStop valid_stop) noexcept
{
    if (stops.empty() || stops.size() > material_lut_max_stops)
        return false;
    double previous = 0.0;
    for (const auto& stop : stops) {
        // Equal positions are allowed: they author a hard step.
        if (!(stop.t >= previous && stop.t <= 1.0) || !valid_stop(stop))
            return false;
        previous = stop.t;
    }
    return true;
}
} // namespace detail

[[nodiscard]] inline bool valid_material_curve(const MaterialCurveValue& curve) noexcept
{
    return detail::valid_material_lut_stops(curve.stops, [](const auto& stop) {
        return std::abs(stop.value) <= material_curve_max_magnitude &&
               stop.mode <= MaterialCurveMode::Smooth;
    });
}

[[nodiscard]] inline bool valid_material_gradient(const MaterialGradientValue& gradient) noexcept
{
    return detail::valid_material_lut_stops(gradient.stops, [](const auto& stop) {
        for (const auto channel : stop.rgba)
            if (!(channel >= 0.0 && channel <= 1.0))
                return false;
        return true;
    });
}

} // namespace noveltea::core

#endif // NOVELTEA_CORE_MATERIAL_PARAMETER_LUT_HPP
