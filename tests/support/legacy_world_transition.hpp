#pragma once

#include "noveltea/world_transition.hpp"
#include "legacy_world_presentation.hpp"

namespace noveltea {

struct TargetedWorldComposition {
    QuadBatch world_composition_batch;
    std::vector<OrderedWorldOverlayBatch> world_overlay_batches;
};

using TargetedPresentationOperation =
    std::variant<core::BackgroundPresentationOperation, core::CameraPanOperation,
                 core::CameraZoomOperation, core::CameraRotationOperation,
                 core::CameraFocusOperation, core::CameraShakeOperation, core::CameraPunchOperation,
                 core::CameraFlashOperation, core::ActorPresentationOperation,
                 core::CharacterGestureOperation, core::PlayMotionOperation,
                 core::TransitionMotionOperation, core::LayoutFinitePresentationOperation>;

struct TargetedPresentationRenderState {
    core::PresentationOperationRef operation;
    TargetedPresentationOperation request;
    float progress = 0.0f;
    bool operator==(const TargetedPresentationRenderState&) const = default;
};

// Temporary legacy-preview/test bridge. It cannot be installed as a live
// PresentationOperationBackendPort; only StageTransitionBackend consumes the
// coordinator's canonical finite operations.
struct LegacyWorldOperationDelivery {
    core::PresentationOperationMetadata metadata;
    core::AuthoredPresentationOperation operation;
};

class WorldTransitionBackend final {
public:
    explicit WorldTransitionBackend(WorldPresentationBackend& world) : m_world(world) {}

    [[nodiscard]] core::Result<void, core::Diagnostics>
    realize(const LegacyWorldOperationDelivery& delivery);
    void advance(const core::RuntimeClockUpdate& clocks);
    void snap_to_target(core::PresentationOperationRef operation);
    void fail_active(core::Diagnostic diagnostic);
    void fail_operation(core::PresentationOperationRef operation, core::Diagnostic diagnostic);
    void reset(core::PresentationCancellationReason reason);

    [[nodiscard]] std::vector<core::BackendOperationAcknowledgement> take_acknowledgements();
    [[nodiscard]] std::vector<CharacterGestureCueCrossing> take_gesture_cues();
    [[nodiscard]] const std::optional<WorldTransitionRenderState>& render_state() const noexcept
    {
        return m_render_state;
    }
    [[nodiscard]] std::vector<TargetedPresentationRenderState> targeted_render_states() const;
    [[nodiscard]] std::vector<LayoutTransitionRenderState> layout_render_states() const;
    [[nodiscard]] std::vector<core::PresentationSnapshotRevision> active_revisions() const;
    [[nodiscard]] core::Result<TargetedWorldComposition, core::Diagnostics>
    compose_targeted_world_batch() const;

private:
    struct ActiveOperation {
        core::PresentationOperationMetadata metadata;
        core::FinitePresentationOperationCommon common;
        core::FinitePresentationOperationTarget target;
        WorldTransitionVisualKind kind = WorldTransitionVisualKind::Fade;
        Color color{};
        animation::TweenHandle tween;
    };

    struct ActiveTargetedOperation {
        core::PresentationOperationMetadata metadata;
        TargetedPresentationOperation request;
        animation::TweenHandle tween;
        std::vector<core::CharacterGestureCueId> emitted_gesture_cues;
        std::optional<WorldPreparedMotionOverride> motion_override;
        mutable bool motion_endpoint_realized = false;
    };

    [[nodiscard]] animation::TweenService& tween_service(core::LayoutClockDomain clock) noexcept;
    [[nodiscard]] const animation::TweenService&
    tween_service(core::LayoutClockDomain clock) const noexcept;
    [[nodiscard]] core::Result<animation::TweenHandle, core::Diagnostic>
    start_tween(const core::FinitePresentationOperationCommon& common);
    [[nodiscard]] std::optional<animation::ScalarTweenSample>
    tween_sample(const core::FinitePresentationOperationCommon& common,
                 animation::TweenHandle handle) const noexcept;
    void cancel_tween(const core::FinitePresentationOperationCommon& common,
                      animation::TweenHandle handle) noexcept;
    void release_tween(const core::FinitePresentationOperationCommon& common,
                       animation::TweenHandle handle) noexcept;
    void publish_running(const core::PresentationOperationMetadata& metadata);
    void publish_completed(const core::PresentationOperationMetadata& metadata);
    void publish_failure(const LegacyWorldOperationDelivery& delivery, core::Diagnostic diagnostic);
    void update_render_state();

    WorldPresentationBackend& m_world;
    std::optional<ActiveOperation> m_active;
    std::vector<ActiveTargetedOperation> m_targeted;
    std::optional<WorldTransitionRenderState> m_render_state;
    std::vector<core::BackendOperationAcknowledgement> m_acknowledgements;
    std::vector<CharacterGestureCueCrossing> m_gesture_cues;
    animation::TweenService m_gameplay_tweens;
    animation::TweenService m_unscaled_tweens;
};

} // namespace noveltea
