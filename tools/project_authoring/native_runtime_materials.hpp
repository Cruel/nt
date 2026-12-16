#pragma once

#include <jsoncons/json.hpp>

namespace noveltea::cli {

// Logical Shader/Material metadata from native owner-resolved Material inputs.
// Shader compiler outputs and physical resources are attached by the next stage.
[[nodiscard]] jsoncons::json
native_runtime_material_metadata(const jsoncons::json& project,
                                 const jsoncons::json& effective_materials);

} // namespace noveltea::cli
