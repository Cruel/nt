#pragma once

#include <jsoncons/json.hpp>
#include <optional>

namespace noveltea::cli {
// The compiler owns prediction metadata. Engine execution never infers Flow
// topology by re-traversing raw compiled gameplay commands.
[[nodiscard]] std::optional<jsoncons::json>
compile_native_flow_prediction(const jsoncons::json& wire, const jsoncons::json& hints);
} // namespace noveltea::cli
