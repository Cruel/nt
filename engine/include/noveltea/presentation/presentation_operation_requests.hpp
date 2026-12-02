#pragma once

#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/presentation_operation_contracts.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/runtime_presentation_contracts.hpp"

#include <span>

namespace noveltea::core {

[[nodiscard]] FinitePresentationOperationTarget
operation_target(const FinitePresentationOperation& operation);
[[nodiscard]] FinitePresentationOperation
lower_finite_operation(const AuthoredPresentationOperation& request);
[[nodiscard]] bool operation_staged_motion(const FinitePresentationOperation& operation) noexcept;
[[nodiscard]] StageNodeAddress stage_motion_address(const MotionOperationTarget& target);
// Select the unique visible mounted Animation at the same semantic address
// used by finite operation delivery. No fallback to Room family data.
[[nodiscard]] const compiled::AnimationVisual*
mounted_motion_visual(const StageSnapshot& stages, const MotionOperationTarget& target);
[[nodiscard]] compiled::AnimationVisual* mounted_motion_visual(StageSnapshot& stages,
                                                               const MotionOperationTarget& target);
[[nodiscard]] bool operation_skippable(const FinitePresentationOperation& operation) noexcept;
[[nodiscard]] bool motion_target_occurrence_matches(
    const std::optional<ResolvedRoomInteractableOccurrenceId>& occurrence,
    const std::optional<InteractableMotionOperationOccurrence>& target) noexcept;
[[nodiscard]] const compiled::Visual*
motion_target_visual(const RuntimePresentationSnapshot& snapshot,
                     const MotionOperationTarget& target) noexcept;
[[nodiscard]] compiled::Visual* motion_target_visual(RuntimePresentationSnapshot& snapshot,
                                                     const MotionOperationTarget& target) noexcept;

[[nodiscard]] Result<CameraFocusCapture, Diagnostics>
capture_camera_focus(const CompiledProject& project, const RuntimePresentationSnapshot& snapshot,
                     const CameraFocusSource& source);

[[nodiscard]] Result<PresentationTargetDraft, Diagnostics>
build_transition_group_target(const PresentationTargetDraft& source,
                              const std::vector<TransitionGroupTargetMutation>& mutations);

} // namespace noveltea::core
