#pragma once

#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/render/editor_gizmo.hpp"

namespace noveltea::editor_preview {

enum class EditTool {
    Select,
    Move,
    Rotate,
    Scale,
    Pivot
};
enum class EditAxis {
    Free,
    X,
    Y,
    Z,
    XY,
    XZ,
    YZ,
    View
};
enum class EditOrientation {
    World,
    Local
};
struct EditOperation {
    EditTool tool = EditTool::Move;
    EditAxis axis = EditAxis::Free;
    EditOrientation orientation = EditOrientation::World;
    bool geometric = false;
};

struct WorldGestureFrame {
    EditOperation operation;
    bool local_fallback = false;
    Vec3 world_axis;
    Vec3 local_rotation_axis;
    EditAxis local_scale_axis = EditAxis::Free;
    Vec3 second_world_axis{};
};

// Decide representability for the complete operation, not for an identity
// delta. The resulting frame is retained for the lifetime of the gesture.
[[nodiscard]] std::optional<WorldGestureFrame>
world_gesture_frame(const core::Mat4& parent, const core::Transform& local, EditOperation operation,
                    std::optional<Vec3> view_axis = {});

struct GizmoHandle {
    EditOperation operation;
    EditorGizmoMesh mesh;
    int priority;
    bool enabled = true;
    struct Capsule {
        Vec3 a;
        Vec3 b;
        float radius;
    };
    std::vector<Capsule> grazing_capsules;
};
[[nodiscard]] std::vector<GizmoHandle> world_gizmo(const core::WorldStageOutputFrame& output,
                                                   Vec3 pivot, const core::Mat4& parent,
                                                   const core::Transform& local,
                                                   EditOperation operation);
[[nodiscard]] std::optional<EditOperation> pick_world_gizmo(std::span<const GizmoHandle> handles,
                                                            const core::SpatialRay& ray);
[[nodiscard]] EditorGizmoMesh world_rotation_sweep(const core::WorldStageOutputFrame& output,
                                                   Vec3 pivot, Vec3 axis, Vec3 start_radial,
                                                   float angle_degrees, bool view_ring);
[[nodiscard]] std::vector<Rect> subtract_gizmo_viewport(std::span<const Rect> clips, Rect cover);

} // namespace noveltea::editor_preview
