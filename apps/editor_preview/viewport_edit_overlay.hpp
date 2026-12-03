#pragma once

#include "noveltea/core/spatial_stage.hpp"

namespace noveltea::editor_preview {

enum class EditTool {
    Move,
    Rotate,
    Scale
};
enum class EditAxis {
    Free,
    X,
    Y,
    Z
};
struct EditOperation {
    EditTool tool = EditTool::Move;
    EditAxis axis = EditAxis::Free;
};

// Canonical authored YXZ angles for a native quaternion. Rotation gestures
// compose in node-local space, never decompose a sheared world matrix.
[[nodiscard]] Vec3 authored_euler(core::Quaternion rotation);
[[nodiscard]] std::optional<Vec2> project_world_point(const core::WorldStageOutputFrame& output,
                                                      Vec3 world);

struct ViewportPickOutput {
    const core::CanvasStageOutputFrame& canvas;
    const core::WorldStageOutputFrame* world = nullptr;
    bool surface = false;
};

[[nodiscard]] const core::MountedStageNode*
pick_viewport_node(const core::StageSnapshot& snapshot, std::span<const ViewportPickOutput> outputs,
                   Rect visible_viewport, Vec2 point);

enum class WorkspaceCameraAction {
    Pan,
    Zoom,
    Orbit,
    Look,
    Fly
};
[[nodiscard]] bool navigate_workspace(core::StageViewOverride& view, Rect viewport,
                                      WorkspaceCameraAction action, Vec3 delta,
                                      std::optional<Vec3> orbit_target = std::nullopt);

// No authoring service or persisted state is owned by this layer. A gesture
// is tied to the currently published focused document and its mounted node.
class ViewportEditOverlay {
public:
    struct Move {
        core::AuthoredStageNodeId source;
        core::StageOccurrenceId occurrence;
        Vec3 position;
        std::optional<Vec3> rotation_degrees;
        std::optional<Vec3> scale;
    };

    [[nodiscard]] bool begin_canvas_move(const core::MountedStage& stage,
                                         const core::CanvasStageOutputFrame& output,
                                         core::StageOccurrenceId occurrence, Vec2 pointer,
                                         std::uint64_t generation, EditOperation operation = {});
    [[nodiscard]] bool begin_world_move(const core::MountedStage& stage,
                                        const core::WorldStageOutputFrame& output,
                                        core::StageOccurrenceId occurrence, Vec2 pointer,
                                        std::uint64_t generation, EditOperation operation = {});
    [[nodiscard]] bool update(Vec2 pointer, std::uint64_t generation);
    [[nodiscard]] core::StageTransformSamples samples(std::uint64_t generation) const;
    [[nodiscard]] std::optional<Move> release(std::uint64_t generation);
    [[nodiscard]] std::optional<core::TransformOverride> promote(std::string id,
                                                                 std::uint64_t generation);
    [[nodiscard]] core::StageTransformSamples displayed_samples(std::uint64_t generation) const;
    [[nodiscard]] std::optional<core::StageTransformSamples>
    samples_after_retirement(std::uint64_t generation, const std::vector<std::string>& ids) const;
    void retire_prefix(std::size_t count);
    [[nodiscard]] bool discard_from(std::string_view id);
    [[nodiscard]] bool rebind(const core::StageSnapshot& snapshot, std::uint64_t previous,
                              std::uint64_t next, const std::vector<std::string>& retired);
    void clear() noexcept
    {
        cancel();
        m_released.clear();
    }
    void cancel() noexcept { m_drag.reset(); }
    [[nodiscard]] bool dragging() const noexcept { return m_drag.has_value(); }

private:
    struct Released {
        std::string id;
        std::uint64_t generation;
        core::AuthoredStageNodeId source;
        core::StageOccurrenceId occurrence;
        core::TransformOverride transform;
    };
    std::vector<Released> m_released;

    struct Drag {
        Move move;
        Vec3 original;
        core::Transform original_transform;
        Vec2 start;
        core::Mat4 reference_to_parent;
        std::uint64_t generation;
        EditOperation operation;
        float viewport_height;
        std::optional<core::WorldStageOutputFrame> world;
        Vec3 world_anchor;
        Vec3 world_normal;
        Vec3 initial_hit;
        core::Mat4 parent_world = core::identity_matrix;
        core::Mat4 reference_to_world = core::identity_matrix;
        std::optional<core::Quaternion> rotation;
    };
    std::optional<Drag> m_drag;
};

} // namespace noveltea::editor_preview
