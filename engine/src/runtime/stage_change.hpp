#pragma once

#include "noveltea/core/session_state.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/runtime/runtime_command_types.hpp"

#include <optional>

namespace noveltea::runtime {

// The innermost running Scene or Dialogue, or nothing outside of both.
[[nodiscard]] std::optional<core::PresentationOwner>
running_stage_invocation(const core::SessionState& state);

// Empty when no such owner exists for the mount. SessionState checks the rest.
[[nodiscard]] std::optional<core::PresentationOwner> resolve_camera_selection_owner(
    const core::SessionState& state, const std::optional<core::PresentationOwner>& invocation,
    core::compiled::CameraSelectionOwner owner, const core::StageMountKey& mount);

// Only the published Stage of `mount`, with the transforms that `state` saves now. Queued changes
// land in `state` before anything publishes them. Empty when the mount is not published.
[[nodiscard]] core::StageSnapshot stage_with_saved_transforms(const core::StageSnapshot& published,
                                                              const core::StageMountKey& mount,
                                                              const core::SessionState& state);

// Saves a change without `look_at`, and uncovers it below inherited Scene layers. A failure leaves
// `state` as it was.
[[nodiscard]] core::Result<core::StageDirectWrite, core::Diagnostics>
write_stage_transform(const core::CompiledProject& project, core::SessionState& state,
                      const core::StageNodeKey& key, const core::StageTransformChange& change);

} // namespace noveltea::runtime
