#pragma once

#include "noveltea/core/spatial_stage.hpp"

namespace noveltea::core {

// Ordinary Stages have no clips or bounded groups and skip frame resolution.
[[nodiscard]] bool uses_canvas_frames(const MountedStage& stage) noexcept;

// Resolves group frames and returns, per node, the clip of the node's own drawable in the
// coordinates of its enclosing group frame. `projected` holds one output matrix per node.
[[nodiscard]] Result<std::vector<std::optional<Rect>>, Diagnostics>
resolve_canvas_frames(const MountedStage& stage, std::span<const Mat4> projected,
                      std::map<StageOccurrenceId, CanvasGroupFrame>& groups);

// Rejects an authored pose, track or Reactive Driver that could turn an unisolated child clip.
[[nodiscard]] Result<void, Diagnostics> validate_canvas_clip_motion(const StageSnapshot& snapshot,
                                                                    const MountedStage& stage);

} // namespace noveltea::core
