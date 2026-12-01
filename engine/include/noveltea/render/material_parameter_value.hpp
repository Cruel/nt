#pragma once

#include "noveltea/core/compiled_project.hpp"
#include "noveltea/render/shader.hpp"

namespace noveltea {

[[nodiscard]] std::optional<ShaderUniformValue>
render_material_parameter_value(const core::compiled::MaterialParameterValue& value) noexcept;

} // namespace noveltea
