#pragma once
#ifndef NOVELTEA_PRESENTATION_PRESENTATION_OPERATION_REQUESTS_HPP
#define NOVELTEA_PRESENTATION_PRESENTATION_OPERATION_REQUESTS_HPP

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
[[nodiscard]] bool operation_skippable(const FinitePresentationOperation& operation) noexcept;

[[nodiscard]] Result<CameraFocusCapture, Diagnostics>
capture_camera_focus(const RuntimePresentationSnapshot& snapshot, const CameraFocusSource& source);

[[nodiscard]] Result<PresentationTargetDraft, Diagnostics>
build_transition_group_target(const PresentationTargetDraft& source,
                              const std::vector<TransitionGroupTargetMutation>& mutations);

} // namespace noveltea::core

#endif // NOVELTEA_PRESENTATION_PRESENTATION_OPERATION_REQUESTS_HPP
