#pragma once
#ifndef NOVELTEA_STAGE_TRANSITION_HPP
#define NOVELTEA_STAGE_TRANSITION_HPP

#include "noveltea/stage_presentation.hpp"
#include "noveltea/world_transition.hpp"

namespace noveltea {

// A finite operation is sampled over retained Stage frames, never over the
// authoring families or a mutable renderer scene. The host submits the sampled
// output batches through the same RenderHost passes as an ordinary Stage.
class StageTransitionBackend final : public PresentationTransitionBackend {
public:
    core::Result<StageMotionPosition, core::Diagnostics>
    stage_playback(const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
                   const PlaybackIdentity* expected, const StageMotionControl* control,
                   const core::RuntimeClockUpdate& clock);
    using PublicationAdmission = std::function<core::Result<void, core::Diagnostics>()>;
    using WholeStageAdmission =
        std::function<bool(WorldTransitionVisualKind, const std::function<bool()>&)>;
    explicit StageTransitionBackend(StagePresentationBackend& stages,
                                    WholeStageAdmission admit_whole_stage = {})
        : m_stages(stages), m_admit_whole_stage(std::move(admit_whole_stage))
    {
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    realize(const core::CoordinatedOperationDelivery& delivery) override;
    [[nodiscard]] core::Result<void, core::Diagnostics> realize_candidate(
        const core::CoordinatedOperationDelivery& delivery, const RealizedStageFrame& target,
        const core::RuntimePresentationSnapshot& snapshot, const PublicationAdmission& admit);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    realize_candidate_group(const core::CoordinatedOperationDelivery& primary,
                            std::span<const core::CoordinatedOperationDelivery> layouts,
                            const RealizedStageFrame& target,
                            const core::RuntimePresentationSnapshot& snapshot,
                            const PublicationAdmission& admit);
    void advance(const core::RuntimeClockUpdate& clocks) override;
    void snap_to_target(core::PresentationOperationRef operation) override;
    void skip_operation(core::PresentationOperationRef operation) override;
    void snap_disposable_model_state() noexcept override;
    void fail_active(core::Diagnostic diagnostic) override;
    void fail_operation(core::PresentationOperationRef operation,
                        core::Diagnostic diagnostic) override;
    void reset(core::PresentationCancellationReason reason) override;

    [[nodiscard]] std::vector<core::BackendOperationAcknowledgement>
    take_acknowledgements() override;
    [[nodiscard]] std::vector<CharacterGestureCueCrossing> take_gesture_cues() override;
    [[nodiscard]] std::vector<StageMotionMarkerCrossing> take_motion_markers() override;
    [[nodiscard]] const std::optional<WorldTransitionRenderState>&
    render_state() const noexcept override
    {
        return m_whole_stage;
    }
    [[nodiscard]] std::vector<LayoutTransitionRenderState> layout_render_states() const override;
    [[nodiscard]] std::vector<core::PresentationSnapshotRevision> active_revisions() const override;
    [[nodiscard]] bool has_targeted_operations() const noexcept;
    // Host controls cannot modify a Sprite while a finite operation owns it.
    [[nodiscard]] core::Result<bool, StageMotionControlError>
    control_motion(StageSpriteKey key, const StageMotionControl& control,
                   const core::RuntimeClockUpdate& clock);
    [[nodiscard]] std::vector<core::PresentationOperationRef> active_targeted_operations() const;
    [[nodiscard]] core::Result<std::vector<RealizedStageOutput>, core::Diagnostics>
    compose(core::PresentationSnapshotRevision revision) const;
    // The first submitted image of a direct transform ease or World Stage
    // Motion uses the initial sample, before the operation is installed.
    [[nodiscard]] core::Result<std::vector<RealizedStageOutput>, core::Diagnostics>
    initial_candidate_outputs(const RealizedStageFrame& candidate,
                              const core::CoordinatedOperationDelivery& delivery) const;
    [[nodiscard]] core::Result<std::vector<RealizedStageOutput>, core::Diagnostics>
    sample_active_world_outputs(const RealizedStageFrame& candidate,
                                const core::CoordinatedOperationDelivery* pending = nullptr) const;
    // Logical queries against the live frame, for Stage Controllers. They follow compose().
    // The ambient samples with every running finite operation, or empty when none moves a Node.
    [[nodiscard]] std::optional<core::StageEvaluationSamples> logical_samples() const;
    [[nodiscard]] bool animates_view(const core::StageOutputSnapshot& output) const;
    // What an animated output shows, given the logical view of its own Camera. Empty on failure.
    [[nodiscard]] std::optional<core::StageViewOverride>
    logical_view(const core::StageOutputSnapshot& output, const core::StageViewOverride& live,
                 const core::StageEvaluationSamples& samples) const;
    // Bound every possible direct Canvas sample before publication, including
    // retained whole-stage endpoints, node blend duplicates, and camera flashes.
    [[nodiscard]] DirectCanvasDemand
    direct_canvas_demand(const RealizedStageFrame& candidate,
                         std::optional<core::PresentationSnapshotRevision> revision,
                         const core::CoordinatedOperationDelivery* pending = nullptr) const;

private:
    struct NodeBlend {
        core::StageNodeOperationTarget target;
        bool slide = false;
    };
    struct CameraBlend {
        core::compiled::CameraView source;
        core::compiled::CameraView target;
    };
    struct DirectTransformEase {
        core::StageNodeOperationTarget target;
        core::StageDirectWrite write;
        // Absent when no predecessor picture shows the Node.
        std::optional<core::Transform> from = std::nullopt;
        core::Transform to = {};
        // Set when the write names the lens. The ease lands on the live lens of the Camera.
        std::optional<core::CameraLens> from_lens = std::nullopt;
    };
    struct RoomCameraEffect {
        core::RetainedRoomCamera selection;
        std::uint32_t output = 0;
        core::StageViewOverride source;
        std::optional<core::PreparedMotionTrack> track = std::nullopt;
        double track_duration_ms = 0;
    };
    // Starts at the neutral view on screen and lands on the live neutral view of `camera`.
    struct CameraSelectionBlend {
        core::StageOutputOperationTarget target;
        core::StageOccurrenceId camera;
        core::StageViewOverride source;
    };
    // Absent when the selection cuts. The advisory says why, if the author can change it.
    struct PreparedCameraSelection {
        std::optional<CameraSelectionBlend> blend = std::nullopt;
        std::optional<core::Diagnostic> advisory = std::nullopt;
    };
    struct CameraFocus {
        core::compiled::WorldPresentationRect bounds;
    };
    struct CameraShake {
        core::compiled::Vector2 amplitude;
        double frequency_hz;
    };
    struct CameraPunch {
        core::compiled::Vector2 translation;
        double zoom_delta;
        double rotation_degrees;
    };
    struct CameraFlash {
        Color color;
        double opacity;
    };
    struct WholeStage {
        WorldTransitionVisualKind kind;
        Color color;
        std::optional<core::MaterialId> material = std::nullopt;
    };
    struct SpriteTrackEffect {
        core::StageNodeOperationTarget target;
        std::string track;
        std::vector<core::compiled::CharacterGestureCue> cues;
        std::vector<core::CharacterGestureCueId> emitted;
        std::optional<core::ModelGesturePlayback> model = std::nullopt;
        std::optional<core::PresentationOwner> audio_owner = std::nullopt;
    };
    struct MaterialBlend {
        std::vector<StageSpriteKey> sprites;
        std::string parameter;
        ShaderUniformValue source;
        ShaderUniformValue target;
        // Set for a Material-wide tween, which also reaches output passes.
        std::optional<core::MaterialId> material_wide;
    };
    struct StageMotionEffect {
        core::StageNodeOperationTarget target;
        core::StageNodeKey resolved_key;
        core::MotionTrack track;
        core::MotionTrackRefKind track_kind = core::MotionTrackRefKind::Record;
        core::compiled::StageMotionPersistence persistence =
            core::compiled::StageMotionPersistence::Transient;
        std::int64_t last_sample_ms = 0;
        bool started_emitted = false;
        std::set<std::size_t> emitted_markers = {};
        std::map<std::size_t, core::MountedCompositionSignal> composition_signals = {};
        core::PreparedMotionTrack prepared;
        std::uint64_t serial = 0;
        std::set<core::MotionChannel> channels = {};
        core::ModelAnimationLibraries clip_libraries = {};
    };
    struct CompositionInputEase {
        struct Input {
            std::uint64_t serial = 0;
            // Absent when the picture already shows the final value.
            std::optional<core::MotionValue> from = std::nullopt;
            std::optional<core::MotionValue> to = std::nullopt;
        };
        core::StageNodeOperationTarget target;
        std::map<std::string, Input> inputs = {};
    };
    using Effect =
        std::variant<WholeStage, NodeBlend, CameraBlend, DirectTransformEase, CameraFocus,
                     CameraShake, CameraPunch, CameraFlash, core::LayoutOperationTarget,
                     PreparedStageMotion, SpriteTrackEffect, MaterialBlend, StageMotionEffect,
                     CompositionInputEase, RoomCameraEffect, CameraSelectionBlend>;
    struct Active {
        core::PresentationOperationMetadata metadata;
        core::FinitePresentationOperationCommon common;
        core::FinitePresentationOperationTarget target;
        Effect effect;
        animation::TweenHandle tween;
        mutable bool endpoint_submitted = false;
        bool motion_sample_ready = false;
    };

    [[nodiscard]] animation::TweenService& clock(core::LayoutClockDomain domain) noexcept;
    [[nodiscard]] const animation::TweenService&
    clock(core::LayoutClockDomain domain) const noexcept;
    [[nodiscard]] float progress(const Active& active) const noexcept;
    [[nodiscard]] std::optional<Effect>
    prepare_material_blend(const RealizedStageFrame& source, const RealizedStageFrame& target,
                           const core::MaterialParameterFiniteEffect& value) const;
    [[nodiscard]] core::Result<RoomCameraEffect, core::Diagnostics>
    prepare_room_camera(const RealizedStageFrame& source, const RealizedStageFrame& target,
                        const core::WholeStageFiniteEffect& effect) const;
    [[nodiscard]] core::Result<core::StageViewOverride, core::Diagnostics>
    room_camera_sample(const RealizedStageFrame& frame, const core::StageViewOverride& target,
                       const core::StageMotionNodeSamples& ambient, const RoomCameraEffect& effect,
                       float progress) const;
    // The view one pan, focus, shake or punch makes of a Canvas view, if `active` is one.
    [[nodiscard]] core::Result<std::optional<core::StageViewOverride>, core::Diagnostics>
    canvas_camera_effect(const core::MountedStage& stage, core::StageOccurrenceId camera_node,
                         const core::Canvas2D& projection, const core::Mat4& world,
                         const Active& active, bool blended) const;
    [[nodiscard]] const RealizedStageOutput*
    realized_output(const core::StageOutputSnapshot& output) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    apply_room_camera_sample(const RealizedStageFrame& frame, RealizedStageOutput& output,
                             const core::StageViewOverride& view) const;
    [[nodiscard]] static bool room_camera_owns(const RoomCameraEffect& effect,
                                               const RealizedStageOutput& output) noexcept;
    [[nodiscard]] static bool blends_output(const CameraSelectionBlend& blend,
                                            const RealizedStageOutput& output) noexcept;
    [[nodiscard]] core::Result<PreparedCameraSelection, core::Diagnostics>
    prepare_camera_selection(const RealizedStageFrame& source, const RealizedStageFrame& target,
                             const core::StageOutputOperationTarget& output) const;
    // The view without Controllers, Reactive Drivers and temporary emphasis. The samples hold every
    // finite operation of the Stage.
    [[nodiscard]] static core::Result<core::StageViewOverride, core::Diagnostics>
    neutral_camera_view(const RealizedStageFrame& frame, const RealizedStageOutput& output,
                        core::StageMotionNodeSamples samples,
                        const core::StageDesiredState& desired);
    [[nodiscard]] static core::Result<core::StageViewOverride, core::Diagnostics>
    camera_selection_sample(const CameraSelectionBlend& blend, const core::StageViewOverride& live,
                            float progress);
    // The neutral view on screen, inside any Camera animation that this output already plays.
    [[nodiscard]] core::Result<core::StageViewOverride, core::Diagnostics>
    displayed_camera_view(const RealizedStageFrame& frame, const RealizedStageOutput& output) const;
    // The active blend of this output, if any.
    [[nodiscard]] core::Result<std::optional<core::StageViewOverride>, core::Diagnostics>
    active_selection_view(const RealizedStageFrame& frame, const RealizedStageOutput& output) const;
    [[nodiscard]] core::Result<CompositionInputEase, core::Diagnostics>
    prepare_input_ease(const RealizedStageFrame& source, const RealizedStageFrame& target,
                       const core::StageNodeOperationTarget& node,
                       const core::CompositionInputEasing& easing) const;
    [[nodiscard]] core::Result<DirectTransformEase, core::Diagnostics>
    prepare_transform_ease(const RealizedStageFrame& source, const RealizedStageFrame& target,
                           const core::StageNodeOperationTarget& node,
                           const core::StageDirectWrite& write) const;
    // Later writes took every channel over.
    [[nodiscard]] bool replaced(const Active& active) const;
    // Ends those operations, before they can emit another marker.
    void retire_replaced();
    // Adds one operation to the finite layer of a Stage. Returns false when it changes nothing.
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    accumulate_finite(const RealizedStageFrame& frame, const core::MountedStage& stage,
                      const Active& active, core::StageMotionNodeSamples& samples,
                      core::StageDesiredState& desired) const;
    [[nodiscard]] core::Result<bool, core::Diagnostics> accumulate_stage_motion(
        const RealizedStageFrame& frame, const core::MountedStage& stage,
        const StageMotionEffect& motion, core::PresentationSnapshotRevision source, double progress,
        core::StageMotionNodeSamples& samples, core::StageDesiredState& desired) const;
    [[nodiscard]] static core::Result<bool, core::Diagnostics>
    accumulate_transform_ease(const RealizedStageFrame& frame, const core::MountedStage& stage,
                              const DirectTransformEase& ease, float progress,
                              core::StageMotionNodeSamples& samples,
                              const core::StageDesiredState& desired);
    // Returns false when it changes nothing on this Stage.
    static bool accumulate_input_ease(const RealizedStageFrame& frame,
                                      const core::MountedStage& stage,
                                      const CompositionInputEase& ease, double progress,
                                      core::StageMotionNodeSamples& samples);
    void acknowledge(const core::PresentationOperationMetadata& metadata,
                     core::BackendOperationFact fact);
    void update_whole_stage();
    [[nodiscard]] core::Result<void, core::Diagnostics> realize_with_admission(
        const core::CoordinatedOperationDelivery& delivery, const RealizedStageFrame* target,
        const core::RuntimePresentationSnapshot* snapshot, const PublicationAdmission& admit);
    void emit_cues(Active& active, std::uint64_t elapsed_ms);
    void publish_motion_markers(Active& active, std::int64_t current_ms,
                                std::span<const core::MotionMarkerCrossing> crossings);
    [[nodiscard]] std::optional<core::Diagnostic>
    emit_motion_markers(Active& active, std::int64_t current_ms, bool include_start);

    StagePresentationBackend& m_stages;
    WholeStageAdmission m_admit_whole_stage;
    std::vector<Active> m_active;
    std::optional<WorldTransitionRenderState> m_whole_stage;
    std::vector<core::BackendOperationAcknowledgement> m_acknowledgements;
    std::vector<CharacterGestureCueCrossing> m_gesture_cues;
    std::vector<StageMotionMarkerCrossing> m_motion_markers;
    animation::TweenService m_gameplay;
    animation::TweenService m_unscaled;
};

} // namespace noveltea

#endif // NOVELTEA_STAGE_TRANSITION_HPP
