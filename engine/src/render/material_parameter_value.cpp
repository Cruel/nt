#include "noveltea/render/material_parameter_value.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <type_traits>

namespace noveltea {

std::optional<ShaderUniformValue>
render_material_parameter_value(const core::compiled::MaterialParameterValue& value) noexcept
{
    return std::visit(
        [](const auto& item) -> std::optional<ShaderUniformValue> {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, double>) {
                if (!std::isfinite(item) || item < -std::numeric_limits<float>::max() ||
                    item > std::numeric_limits<float>::max())
                    return std::nullopt;
                return ShaderUniformValue{static_cast<float>(item)};
            } else if constexpr (std::is_same_v<T, std::array<double, 2>>) {
                return ShaderUniformValue{
                    std::array<float, 2>{static_cast<float>(item[0]), static_cast<float>(item[1])}};
            } else if constexpr (std::is_same_v<T, std::array<double, 3>>) {
                return ShaderUniformValue{std::array<float, 3>{static_cast<float>(item[0]),
                                                               static_cast<float>(item[1]),
                                                               static_cast<float>(item[2])}};
            } else if constexpr (std::is_same_v<T, std::array<double, 4>>) {
                return ShaderUniformValue{
                    std::array<float, 4>{static_cast<float>(item[0]), static_cast<float>(item[1]),
                                         static_cast<float>(item[2]), static_cast<float>(item[3])}};
            } else if constexpr (std::is_same_v<T, core::compiled::MaterialColorValue>) {
                return ShaderUniformValue{
                    ShaderColor{static_cast<float>(item.r), static_cast<float>(item.g),
                                static_cast<float>(item.b), static_cast<float>(item.a)}};
            } else if constexpr (std::is_same_v<T, std::int64_t>) {
                if (!core::compiled::material_int_is_exact(item))
                    return std::nullopt;
                return ShaderUniformValue{static_cast<int>(item)};
            } else if constexpr (std::is_same_v<T, core::MaterialCurveValue>) {
                if (!core::valid_material_curve(item))
                    return std::nullopt;
                return ShaderUniformValue{item};
            } else if constexpr (std::is_same_v<T, core::MaterialGradientValue>) {
                if (!core::valid_material_gradient(item))
                    return std::nullopt;
                return ShaderUniformValue{item};
            } else {
                return ShaderUniformValue{item};
            }
        },
        value);
}

namespace {

struct LutSegment {
    std::size_t from = 0;
    std::size_t to = 0;
    double progress = 0.0;
};

template<typename Stops> LutSegment lut_segment(const Stops& stops, double t) noexcept
{
    // The last of several stops at one position wins, so equal positions step.
    const auto next = std::upper_bound(stops.begin(), stops.end(), t,
                                       [](double at, const auto& stop) { return at < stop.t; });
    if (next == stops.begin())
        return {};
    const auto from = static_cast<std::size_t>(next - stops.begin()) - 1;
    if (next == stops.end())
        return {from, from, 0.0};
    return {from, from + 1, (t - stops[from].t) / (stops[from + 1].t - stops[from].t)};
}

double srgb_to_linear(double value) noexcept
{
    return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
}

} // namespace

BakedMaterialLut bake_material_lut(std::span<const ShaderUniformValue* const> values)
{
    BakedMaterialLut lut;
    if (values.empty() || values.size() > std::numeric_limits<std::uint16_t>::max())
        return lut;
    lut.rows = static_cast<std::uint16_t>(values.size());
    lut.texels.resize(values.size() * material_lut_width * 4);
    for (std::size_t row = 0; row < values.size(); ++row) {
        const auto row_v =
            static_cast<float>((static_cast<double>(row) + 0.5) / static_cast<double>(lut.rows));
        auto& parameter = lut.parameters.emplace_back(std::array<float, 4>{row_v, 0, 0, 0});
        float* texel = lut.texels.data() + row * material_lut_width * 4;
        const auto position = [](std::size_t column) {
            return static_cast<double>(column) / (material_lut_width - 1);
        };
        if (const auto* curve = std::get_if<core::MaterialCurveValue>(values[row]);
            curve && core::valid_material_curve(*curve)) {
            const auto& stops = curve->stops;
            const auto [low, high] =
                std::ranges::minmax(stops, {}, &core::MaterialCurveStop::value);
            const double range = high.value - low.value;
            parameter = {row_v, static_cast<float>(low.value), static_cast<float>(high.value), 1};
            for (std::size_t column = 0; column < material_lut_width; ++column) {
                auto [from, to, progress] = lut_segment(stops, position(column));
                if (stops[from].mode == core::MaterialCurveMode::Smooth)
                    progress = progress * progress * (3.0 - 2.0 * progress);
                const double value = std::lerp(stops[from].value, stops[to].value, progress);
                const auto normalized = static_cast<float>(
                    range > 0.0 ? std::clamp((value - low.value) / range, 0.0, 1.0) : 0.0);
                std::fill_n(texel + column * 4, 4, normalized);
            }
        } else if (const auto* gradient = std::get_if<core::MaterialGradientValue>(values[row]);
                   gradient && core::valid_material_gradient(*gradient)) {
            const auto& stops = gradient->stops;
            parameter = {row_v, 0, 1, 1};
            for (std::size_t column = 0; column < material_lut_width; ++column) {
                const auto [from, to, progress] = lut_segment(stops, position(column));
                for (std::size_t channel = 0; channel < 4; ++channel) {
                    double left = stops[from].rgba[channel];
                    double right = stops[to].rgba[channel];
                    if (channel < 3) {
                        left = srgb_to_linear(left);
                        right = srgb_to_linear(right);
                    }
                    texel[column * 4 + channel] =
                        static_cast<float>(std::lerp(left, right, progress));
                }
            }
        }
    }
    return lut;
}

} // namespace noveltea
