#pragma once
#include "noveltea/core/prepared_model.hpp"
#include <functional>

namespace noveltea::core {
// Anonymous flat joints correspond directly to Model Node indices. Model hierarchy
// and signed rest transforms remain owned by the Prepared Model.
using ModelClipPose = std::vector<TransformOverride>;
[[nodiscard]] bool
visit_model_clip_samples(std::span<const std::byte> bytes, std::uint32_t node_count,
                         std::span<const float> seconds,
                         const std::function<bool(float, const ModelClipPose&)>& visit);
[[nodiscard]] std::optional<ModelClipPose>
sample_model_clip(std::span<const std::byte> bytes, std::uint32_t node_count, float seconds);
} // namespace noveltea::core
