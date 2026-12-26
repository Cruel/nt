#pragma once
#ifndef NOVELTEA_CORE_MODEL_OZZ_EVALUATOR_HPP
#define NOVELTEA_CORE_MODEL_OZZ_EVALUATOR_HPP

#include "noveltea/core/model_playback.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>

namespace noveltea::core {

// Anonymous flat joints correspond directly to Model Node indices. Model hierarchy
// and signed rest transforms remain owned by the Prepared Model.
[[nodiscard]] bool
visit_model_clip_samples(std::span<const std::byte> bytes, std::uint32_t node_count,
                         std::span<const float> seconds,
                         const std::function<bool(float, const ModelClipPose&)>& visit);

[[nodiscard]] std::optional<ModelClipPose>
sample_model_clip(std::span<const std::byte> bytes, std::uint32_t node_count, float seconds);

// Returns the compiled runtime Ozz evaluator when NOVELTEA_ENABLE_OZZ_ANIMATION is enabled,
// or an empty evaluator on static-only builds.
[[nodiscard]] ModelClipEvaluator default_model_clip_evaluator();

} // namespace noveltea::core

#endif // NOVELTEA_CORE_MODEL_OZZ_EVALUATOR_HPP
