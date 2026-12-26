#pragma once
#ifndef NOVELTEA_RENDER_MATERIAL_PARAMETER_VALUE_HPP
#define NOVELTEA_RENDER_MATERIAL_PARAMETER_VALUE_HPP

#include "noveltea/core/compiled_types.hpp"
#include "noveltea/render/shader.hpp"

namespace noveltea {

[[nodiscard]] std::optional<ShaderUniformValue>
render_material_parameter_value(const core::compiled::MaterialParameterValue& value) noexcept;

} // namespace noveltea

#endif // NOVELTEA_RENDER_MATERIAL_PARAMETER_VALUE_HPP
