#pragma once
#ifndef NOVELTEA_CORE_FOCUSED_MODEL_PREVIEW_HPP
#define NOVELTEA_CORE_FOCUSED_MODEL_PREVIEW_HPP

#include "noveltea/core/model_playback.hpp"

namespace noveltea::core {

// The standalone Asset adapter has exactly one Model. A Stage or Composition
// adapter must specify the address of its single auditioned occurrence.
// This is a disposable editor document policy, never a saved Model field.
struct FocusedModelPreviewFadePolicy {
    ModelPreviewFadePolicy layers;
    std::optional<StageNodeAddress> target;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_FOCUSED_MODEL_PREVIEW_HPP
