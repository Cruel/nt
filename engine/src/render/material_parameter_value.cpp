#include "noveltea/render/material_parameter_value.hpp"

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
            } else {
                return ShaderUniformValue{item};
            }
        },
        value);
}

} // namespace noveltea
