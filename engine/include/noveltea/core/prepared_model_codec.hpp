#pragma once

#include "noveltea/core/prepared_model.hpp"
#include "noveltea/core/result.hpp"

#include <span>

namespace noveltea::core {

inline constexpr std::uint32_t prepared_model_version = 1;

[[nodiscard]] DiagnosticResult<std::vector<std::byte>>
encode_prepared_model(const PreparedModel& model);
[[nodiscard]] DiagnosticResult<PreparedModel>
decode_prepared_model(std::span<const std::byte> bytes);

} // namespace noveltea::core
