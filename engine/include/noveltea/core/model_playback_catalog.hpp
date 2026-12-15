#pragma once
#include "noveltea/core/model_playback.hpp"

namespace noveltea::core {
// Resolve the sparse channel masks of an animation library in target node space.
[[nodiscard]] DiagnosticResult<std::vector<ModelClipDefinition>>
model_vrma_clip_catalog(const PreparedModel& library, const PreparedModel& target);
[[nodiscard]] DiagnosticResult<ModelPlaybackCatalog>
model_playback_catalog(const PreparedModel& model, const PreparedModelStaticOccurrence& occurrence,
                       std::span<const std::uint32_t> excluded);
} // namespace noveltea::core
