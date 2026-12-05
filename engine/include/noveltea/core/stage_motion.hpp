#pragma once

#include "noveltea/core/presentation_operation_contracts.hpp"

namespace noveltea::core {

struct StageSnapshot;
[[nodiscard]] StageNodeAddress stage_motion_address(const MotionOperationTarget& target);
// Select the unique visible mounted Animation at the same semantic address
// used by finite operation delivery. No fallback to Room family data.
[[nodiscard]] const compiled::AnimationVisual*
mounted_motion_visual(const StageSnapshot& stages, const MotionOperationTarget& target);
[[nodiscard]] compiled::AnimationVisual* mounted_motion_visual(StageSnapshot& stages,
                                                               const MotionOperationTarget& target);

} // namespace noveltea::core
