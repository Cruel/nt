#pragma once
#ifndef NOVELTEA_RENDER_MATERIAL_PARAMETER_VALUE_HPP
#define NOVELTEA_RENDER_MATERIAL_PARAMETER_VALUE_HPP

#include "noveltea/core/compiled_types.hpp"
#include "noveltea/render/shader.hpp"

#include <span>

namespace noveltea {

[[nodiscard]] std::optional<ShaderUniformValue>
render_material_parameter_value(const core::compiled::MaterialParameterValue& value) noexcept;

inline constexpr std::uint16_t material_lut_width = 128;

// One 128-texel row per value, normalized to [0, 1] per row.
struct BakedMaterialLut {
    std::uint16_t rows = 0;
    std::vector<float> texels;
    // Packed uniform per value: (row V, minimum, maximum, active).
    std::vector<std::array<float, 4>> parameters;
};

// Curves fill all four channels. Gradients interpolate in linear light. Any other value bakes an
// inactive row, which the shader helpers read as zero.
[[nodiscard]] BakedMaterialLut bake_material_lut(std::span<const ShaderUniformValue* const> values);

} // namespace noveltea

#endif // NOVELTEA_RENDER_MATERIAL_PARAMETER_VALUE_HPP
