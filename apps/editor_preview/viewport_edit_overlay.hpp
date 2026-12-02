#pragma once

#include "noveltea/core/spatial_stage.hpp"

namespace noveltea::editor_preview {

// No authoring service or persisted state is owned by this layer. A gesture
// is tied to the currently published focused document and its mounted node.
class ViewportEditOverlay {
public:
    struct Move {
        core::AuthoredStageNodeId source;
        core::StageOccurrenceId occurrence;
        Vec3 position;
    };

    [[nodiscard]] bool begin_canvas_move(const core::MountedStage& stage,
                                         const core::CanvasStageOutputFrame& output,
                                         core::StageOccurrenceId occurrence, Vec2 pointer,
                                         std::uint64_t generation);
    [[nodiscard]] bool update(Vec2 pointer, std::uint64_t generation);
    [[nodiscard]] core::StageTransformSamples samples(std::uint64_t generation) const;
    [[nodiscard]] std::optional<Move> release(std::uint64_t generation);
    void cancel() noexcept { m_drag.reset(); }
    [[nodiscard]] bool dragging() const noexcept { return m_drag.has_value(); }

private:
    struct Drag {
        Move move;
        Vec3 original;
        Vec2 start;
        core::Mat4 reference_to_parent;
        std::uint64_t generation;
    };
    std::optional<Drag> m_drag;
};

} // namespace noveltea::editor_preview
