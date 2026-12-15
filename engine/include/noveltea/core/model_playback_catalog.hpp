#pragma once
#include "noveltea/core/model_playback.hpp"

namespace noveltea::core {
[[nodiscard]] DiagnosticResult<ModelPlaybackCatalog>
model_playback_catalog(const PreparedModel& model, const PreparedModelStaticOccurrence& occurrence,
                       std::span<const std::uint32_t> excluded);
} // namespace noveltea::core
