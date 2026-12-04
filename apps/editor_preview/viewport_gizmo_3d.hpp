#pragma once

#include "noveltea/core/spatial_stage.hpp"

namespace noveltea::editor_preview {

enum class EditTool {
    Move,
    Rotate,
    Scale,
    Pivot
};
enum class EditAxis {
    Free,
    X,
    Y,
    Z
};
enum class EditOrientation {
    World,
    Local
};
struct EditOperation {
    EditTool tool = EditTool::Move;
    EditAxis axis = EditAxis::Free;
    EditOrientation orientation = EditOrientation::World;
};

struct WorldGestureFrame {
    EditOperation operation;
    bool local_fallback = false;
    Vec3 world_axis;
    Vec3 local_rotation_axis;
    EditAxis local_scale_axis = EditAxis::Free;
};

// Decide representability for the complete operation, not for an identity
// delta. The resulting frame is retained for the lifetime of the gesture.
[[nodiscard]] std::optional<WorldGestureFrame> world_gesture_frame(const core::Mat4& parent,
                                                                   const core::Transform& local,
                                                                   EditOperation operation);

} // namespace noveltea::editor_preview
