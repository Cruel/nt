#pragma once

#include <noveltea/core/prepared_model.hpp>

namespace noveltea::authoring {

// Fills PreparedModelPrimitive::mouth_mask on every morphed mesh that has mouth motion.
void prepare_mouth_masks(core::PreparedModel& model);

} // namespace noveltea::authoring
