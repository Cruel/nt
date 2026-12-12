#pragma once
#include "model_preparation.hpp"
#include "model_ozz.hpp"

namespace noveltea::authoring {
using ConvertedModelClip = core::Result<std::vector<std::byte>, std::string>;
[[nodiscard]] ConvertedModelClip convert_model_clip(const ModelClipMetadata& clip,
                                                    std::uint32_t node_count);
[[nodiscard]] core::DiagnosticResult<void> convert_model_clips(ModelPreparation& prepared);
} // namespace noveltea::authoring
