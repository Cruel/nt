#pragma once

#include "noveltea/render/material.hpp"

#include <jsoncons/json_fwd.hpp>

#include <string_view>

namespace noveltea {

[[nodiscard]] ShaderMaterialProjectParseResult
parse_shader_material_project_json(std::string_view source);
[[nodiscard]] ShaderMaterialProjectParseResult
parse_shader_material_project_json_value(const jsoncons::basic_json<char>& value);

} // namespace noveltea
