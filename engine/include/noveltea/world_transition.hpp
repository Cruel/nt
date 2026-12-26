#pragma once
#ifndef NOVELTEA_WORLD_TRANSITION_HPP
#define NOVELTEA_WORLD_TRANSITION_HPP

#include "noveltea/animation/tween_service.hpp"
#include "noveltea/core/motion_track.hpp"
#include "noveltea/core/presentation_operation_contracts.hpp"
#include "noveltea/core/runtime_clock.hpp"
#include "noveltea/core/stage_node_key.hpp"
#include "noveltea/math/geometry.hpp"
#include "noveltea/presentation/presentation_coordinator.hpp"

#include <chrono>
#include <optional>
#include <variant>
#include <vector>

namespace noveltea {

enum class WorldTransitionVisualKind : std::uint8_t {
    Fade,
    Dissolve,
    Material,
};

struct WorldTransitionRenderState {
    core::PresentationOperationRef operation;
    core::PresentationSnapshotRevision source;
    core::PresentationSnapshotRevision target;
    WorldTransitionVisualKind kind = WorldTransitionVisualKind::Fade;
    Color color{};
    float progress = 0.0f;
    std::optional<core::MaterialId> material = std::nullopt;
    bool operator==(const WorldTransitionRenderState& other) const noexcept
    {
        return operation == other.operation && source == other.source && target == other.target &&
               kind == other.kind && color.r == other.color.r && color.g == other.color.g &&
               color.b == other.color.b && color.a == other.color.a && progress == other.progress &&
               material == other.material;
    }
};

struct WorldTransitionScenePlan {
    bool render_source = false;
    bool render_target = false;
    bool blend_completed_scenes = false;
    std::uint8_t native_scene_target_count = 0;

    bool operator==(const WorldTransitionScenePlan&) const = default;
};

[[nodiscard]] WorldTransitionScenePlan
make_world_transition_scene_plan(const WorldTransitionRenderState& state) noexcept;

struct CharacterGestureCueCrossing {
    core::PresentationOperationRef operation;
    core::CharacterGestureCueId cue;
    core::compiled::CharacterGestureCue payload;
    std::optional<core::PresentationOwner> audio_owner = std::nullopt;
    bool operator==(const CharacterGestureCueCrossing&) const = default;
};

struct StageMotionMarkerCrossing {
    core::PresentationOperationRef operation;
    core::StageNodeKey target;
    std::size_t authored_index = 0;
    core::MotionMarker marker;
    std::optional<core::MountedCompositionSignal> composition_signal = std::nullopt;
    bool operator==(const StageMotionMarkerCrossing&) const = default;
};

struct LayoutTransitionRenderState {
    core::PresentationOperationRef operation;
    core::LayoutOperationTarget target;
    core::PresentationRevisionBinding revisions;
    float progress = 0.0f;
    bool operator==(const LayoutTransitionRenderState&) const = default;
};

// Host operation lifecycle, independent of a particular spatial realizer.
class PresentationTransitionBackend : public core::PresentationOperationBackendPort {
public:
    virtual void advance(const core::RuntimeClockUpdate& clocks) = 0;
    virtual void snap_to_target(core::PresentationOperationRef operation) = 0;
    virtual void skip_operation(core::PresentationOperationRef operation)
    {
        snap_to_target(operation);
    }
    // Semantic Skip may settle without changing any published Stage record.
    virtual void snap_disposable_model_state() noexcept {}
    virtual void fail_active(core::Diagnostic diagnostic) = 0;
    virtual void fail_operation(core::PresentationOperationRef operation,
                                core::Diagnostic diagnostic) = 0;
    [[nodiscard]] virtual std::vector<core::BackendOperationAcknowledgement>
    take_acknowledgements() = 0;
    [[nodiscard]] virtual std::vector<CharacterGestureCueCrossing> take_gesture_cues() = 0;
    [[nodiscard]] virtual std::vector<StageMotionMarkerCrossing> take_motion_markers()
    {
        return {};
    }
    [[nodiscard]] virtual const std::optional<WorldTransitionRenderState>&
    render_state() const noexcept = 0;
    [[nodiscard]] virtual std::vector<LayoutTransitionRenderState> layout_render_states() const = 0;
    [[nodiscard]] virtual std::vector<core::PresentationSnapshotRevision>
    active_revisions() const = 0;
};

} // namespace noveltea

#endif // NOVELTEA_WORLD_TRANSITION_HPP
