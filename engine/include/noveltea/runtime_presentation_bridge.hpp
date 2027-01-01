#pragma once
#ifndef NOVELTEA_RUNTIME_PRESENTATION_BRIDGE_HPP
#define NOVELTEA_RUNTIME_PRESENTATION_BRIDGE_HPP

#include "noveltea/presentation/presentation_coordinator.hpp"
#include "noveltea/assets/mandatory_asset_gate.hpp"
#include "noveltea/runtime/runtime_contracts.hpp"
#include "noveltea/runtime/runtime_ports.hpp"
#include "noveltea/runtime_audio_adapter.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

namespace noveltea {

class PresentationTransitionBackend;
class CinematicVideoPlaybackHost;

struct RuntimeCharacterPresentationCue {
    core::PresentationOperationRef operation;
    core::CharacterGestureCueId cue;
    core::CharacterGestureEventId event;
    bool operator==(const RuntimeCharacterPresentationCue&) const = default;
};

struct RuntimeStageMotionMarker {
    core::PresentationOperationRef operation;
    core::StageNodeKey target;
    std::size_t authored_index = 0;
    std::string name;
    std::string signal;
    std::optional<std::variant<bool, std::int64_t, double, std::string>> payload;
    std::optional<core::MountedCompositionSignal> composition_signal = std::nullopt;
    bool operator==(const RuntimeStageMotionMarker&) const = default;
};

struct RuntimePresentationDispatchResult {
    struct OperationPublication {
        core::PresentationOperationId operation;
        bool admitted;
        std::vector<core::RuntimeInputMessage> fallback_cancel_inputs;
    };
    std::optional<OperationPublication> operation_publication;
    std::vector<core::RuntimeInputMessage> inputs;
    std::vector<RuntimeCharacterPresentationCue> character_presentation_cues;
    std::vector<RuntimeStageMotionMarker> stage_motion_markers;
    core::Diagnostics diagnostics;
    // Informational diagnostics must not participate in publication failure or rollback.
    core::Diagnostics advisories = {};
};

struct RuntimePresentationFastForwardResult {
    core::PresentationFastForwardDisposition disposition =
        core::PresentationFastForwardDisposition::Idle;
    std::vector<core::RuntimeInputMessage> inputs;
    std::vector<RuntimeStageMotionMarker> stage_motion_markers;
    core::Diagnostics diagnostics;
};

class RuntimePresentationBridge final : public runtime::PresentationRuntimePort,
                                        private core::PresentationSnapshotBackendPort,
                                        private core::PresentationOperationBackendPort {
public:
    explicit RuntimePresentationBridge(RuntimeAudioAdapter& audio);
    void
    bind_drop_mask_source(std::function<core::DropMaskLookup(const core::StageSnapshot&)> source)
    {
        m_drop_mask_source = std::move(source);
    }
    [[nodiscard]] core::DropMaskLookup
    drop_masks(const core::StageSnapshot& snapshot) const override
    {
        return m_drop_mask_source ? m_drop_mask_source(snapshot) : core::DropMaskLookup{};
    }
    using StageImpulseSink =
        std::function<void(const core::StageNodeKey&, const core::StageImpulse&)>;
    void bind_stage_impulses(StageImpulseSink sink) { m_stage_impulse_sink = std::move(sink); }
    void inject_stage_impulse(const core::StageNodeKey& key,
                              const core::StageImpulse& impulse) override
    {
        if (m_stage_impulse_sink)
            m_stage_impulse_sink(key, impulse);
    }
    using ParticleBurstSink = std::function<void(const core::StageNodeKey&, std::uint32_t)>;
    void bind_particle_bursts(ParticleBurstSink sink) { m_particle_burst_sink = std::move(sink); }
    void trigger_particle_burst(const core::StageNodeKey& key, std::uint32_t count) override
    {
        if (m_particle_burst_sink)
            m_particle_burst_sink(key, count);
    }
    using StagePlayback = std::function<core::Result<StageMotionPosition, core::Diagnostics>(
        const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
        const PlaybackIdentity* expected, const StageMotionControl* control)>;
    void bind_stage_playback(StagePlayback playback) { m_stage_playback = std::move(playback); }
    core::Result<StageMotionPosition, core::Diagnostics>
    stage_playback(const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
                   const PlaybackIdentity* expected, const StageMotionControl* control) override
    {
        if (m_stage_playback)
            return m_stage_playback(key, occurrence, expected, control);
        return PresentationRuntimePort::stage_playback(key, occurrence, expected, control);
    }
    [[nodiscard]] core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_playback(const core::CinematicPlaybackFilter& filter,
                       const PlaybackIdentity* expected,
                       const StageMotionControl* control) override;
    [[nodiscard]] core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_audio_control(core::PresentationOperationId operation,
                            const PlaybackIdentity* expected, std::optional<float> volume,
                            std::optional<bool> muted) override;
    [[nodiscard]] std::vector<core::CinematicPlaybackTerminal> take_cinematic_terminals() override;
    void detach_operation_completion(core::PresentationOperationId operation) noexcept override;
    void skip_presentation_operation(core::PresentationOperationId operation) noexcept override;
    void bind_model_pose_source(
        std::function<core::ModelPoseInputMap(const core::StageSnapshot&)> source)
    {
        m_model_pose_source = std::move(source);
    }
    [[nodiscard]] core::ModelPoseInputMap
    model_pose_inputs(const core::StageSnapshot& snapshot) const override
    {
        return m_model_pose_source ? m_model_pose_source(snapshot) : core::ModelPoseInputMap{};
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconcile_snapshot(const core::RuntimePresentationSnapshot& snapshot) override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconcile_operation_snapshot(const core::RuntimePresentationSnapshot& snapshot,
                                 core::PresentationOperationId operation) override;
    [[nodiscard]] bool
    operation_publication_pending(core::PresentationOperationId operation) const noexcept override
    {
        return m_pending_snapshot_operation == operation;
    }
    [[nodiscard]] core::Result<runtime::PresentationAcceptance, core::Diagnostics>
    accept(const core::PresentationOperation& operation) override;
    [[nodiscard]] core::Result<runtime::PresentationAcceptance, core::Diagnostics>
    accept_group(std::span<const core::PresentationOperation> operations) override;
    [[nodiscard]] std::span<const core::CoordinatedOperationDelivery>
    admission_layout_deliveries() const noexcept
    {
        return m_admission_layout_deliveries;
    }
    [[nodiscard]] core::Result<runtime::PresentationAcceptance, core::Diagnostics>
    accept(const core::AudioOperation& operation) override;
    [[nodiscard]] core::Result<std::size_t, core::Diagnostics>
    seek_audio(const core::AudioSeekOperation& operation) override;
    void set_audio_replay(bool active) override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    settle_audio_replay(core::AudioOperationId operation,
                        core::AudioBoundaryOutcome outcome) override;
    [[nodiscard]] RuntimePresentationDispatchResult flush();
    [[nodiscard]] core::Diagnostics
    set_active_text_phase(core::ActiveTextPresentationPhase phase,
                          std::optional<core::InputFlowBlockerHandle> line_wait = std::nullopt);
    [[nodiscard]] std::optional<core::PresentationOperationId> superseded_active_text_operation(
        core::InputFlowBlockerHandle line_wait) const noexcept override;
    [[nodiscard]] core::Diagnostics
    reconcile_publication(const core::RuntimePresentationSnapshot& snapshot);
    [[nodiscard]] core::Diagnostics update_active_scene_prediction(
        const std::optional<runtime::RuntimeSceneExecutionSnapshot>& active_scene,
        const runtime::FlowPredictionContext& context = {});
    [[nodiscard]] core::Diagnostics update_active_dialogue_prediction(
        const std::optional<runtime::RuntimeDialogueExecutionSnapshot>& active_dialogue,
        const runtime::FlowPredictionContext& context = {});
    [[nodiscard]] core::Diagnostics update_resident_room_prediction(
        const std::optional<runtime::ResidentRoomPredictionRoot>& resident_room,
        const runtime::FlowPredictionContext& context = {});
    [[nodiscard]] core::Result<void, core::Diagnostics>
    prime_snapshot_backend(const core::RuntimePresentationSnapshot& snapshot);
    [[nodiscard]] core::Result<bool, core::Diagnostics> prepare_published_snapshot_resources();
    [[nodiscard]] core::Result<void, core::Diagnostics>
    commit_prepared_published_snapshot_resources();
    void begin_locale_media_transition();
    void bind_locale_media_transition_backend(std::function<void(std::uint64_t)> backend);
    [[nodiscard]] core::Result<void, core::Diagnostics> reapply_published_snapshot_backend();
    void cancel_prepared_published_snapshot_resources() noexcept;
    [[nodiscard]] RuntimePresentationDispatchResult poll_audio();
    [[nodiscard]] RuntimePresentationFastForwardResult fast_forward_one();
    // True while a deliberate skip belongs to a cinematic, so Space and Enter address it too.
    [[nodiscard]] bool cinematic_claims_skip() const noexcept
    {
        return m_coordinator.cinematic_skip_target().has_value();
    }
    void snap_audio_filters() noexcept override;
    void terminate(core::PresentationCancellationReason reason) override;
    void begin_replacement(core::PresentationCancellationReason reason);
    void finish_replacement(bool admitted) noexcept;
    void bind_presentation_id_allocator(std::function<core::PresentationOperationId()> allocator);
    void bind_audio_id_allocator(std::function<core::AudioOperationId()> allocator);
    using SnapshotAdmission = std::function<core::Result<void, core::Diagnostics>()>;
    using SnapshotBackend = std::function<core::Result<void, core::Diagnostics>(
        const core::RuntimePresentationSnapshot&, const SnapshotAdmission&,
        const core::CoordinatedOperationDelivery*)>;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    bind_snapshot_backend(SnapshotBackend backend);
    void bind_world_transition_backend(PresentationTransitionBackend* backend) noexcept;
    void bind_cinematic_video_host(CinematicVideoPlaybackHost* host) noexcept;
    void bind_mandatory_asset_gate(assets::MandatoryAssetGate* gate) noexcept;
    [[nodiscard]] bool mandatory_assets_pending() const noexcept;
    [[nodiscard]] bool mandatory_asset_commit_held() const noexcept
    {
        return m_hold_mandatory_commit;
    }
    [[nodiscard]] bool mandatory_assets_failed() const noexcept;
    [[nodiscard]] bool mandatory_asset_overlay_visible() const noexcept;
    [[nodiscard]] const core::LoadingProgress* mandatory_asset_progress() const noexcept;
    [[nodiscard]] std::vector<core::AssetId> deferred_videos() const;
    [[nodiscard]] std::uint64_t deferred_video_wait_generation() const noexcept;
    [[nodiscard]] core::DiagnosticResult<void>
    notify_prepared_video_installed(const core::AssetId& asset_id) noexcept;
    [[nodiscard]] core::DiagnosticResult<void>
    notify_placeholder_video_installed(const core::AssetId& asset_id) noexcept;

    [[nodiscard]] const core::PresentationCheckpointStatus&
    checkpoint_status() const noexcept override
    {
        return m_coordinator.checkpoint_status();
    }
    [[nodiscard]] bool
    presentation_operation_active(core::PresentationOperationId operation) const noexcept override;
    [[nodiscard]] bool composition_signal_deliveries_pending() const noexcept override
    {
        return !m_pending_composition_markers.empty();
    }
    [[nodiscard]] bool
    consume_composition_marker(const core::CompositionSignalInput& input) override;
    [[nodiscard]] bool has_active_visual_operation() const noexcept override
    {
        return m_coordinator.has_active_visual_operation();
    }
    [[nodiscard]] bool stage_channel_write_active(std::uint64_t serial) const noexcept override
    {
        return m_coordinator.stage_channel_write_active(serial);
    }

private:
    StagePlayback m_stage_playback;
    StageImpulseSink m_stage_impulse_sink;
    ParticleBurstSink m_particle_burst_sink;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconcile(const core::RuntimePresentationSnapshot& snapshot) override;
    void admit_acoustics(const core::RuntimePresentationSnapshot& snapshot);
    [[nodiscard]] core::Result<void, core::Diagnostics> commit_pending_mandatory_snapshot();
    [[nodiscard]] bool
    include_undelivered_cinematic_media(core::PresentationSnapshotRevision revision);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    realize(const core::CoordinatedOperationDelivery& delivery) override;
    void reset(core::PresentationCancellationReason reason) override;
    [[nodiscard]] core::Diagnostics poll_audio_preparations();
    [[nodiscard]] RuntimePresentationDispatchResult drain_backend_facts();
    [[nodiscard]] std::optional<core::RuntimeInputMessage>
    terminal_input(const core::PresentationOperationLifecycle& lifecycle, bool completed,
                   std::optional<core::Diagnostic> failure = std::nullopt,
                   std::optional<PlaybackWaitOutcomeKind> outcome = std::nullopt) const;
    void queue_composition_marker(const RuntimeStageMotionMarker& marker,
                                  std::vector<core::RuntimeInputMessage>& inputs);

    RuntimeAudioAdapter& m_audio;
    std::function<core::DropMaskLookup(const core::StageSnapshot&)> m_drop_mask_source;
    std::function<core::ModelPoseInputMap(const core::StageSnapshot&)> m_model_pose_source;
    core::PresentationCoordinator m_coordinator;
    bool m_audio_replay = false;
    std::vector<core::BackendOperationAcknowledgement> m_held_audio_replay_facts;
    struct RetainedReplacement {
        core::PresentationCoordinator coordinator;
        std::vector<core::BackendOperationAcknowledgement> facts;
        bool audio_replay;
        std::vector<core::BackendOperationAcknowledgement> held_audio_replay_facts;
        std::optional<core::PresentationOperationId> active_text_operation;
        core::ActiveTextPresentationPhase active_text_phase;
        std::optional<core::InputFlowBlockerHandle> active_text_line_wait;
        std::vector<RuntimeStageMotionMarker> deferred_motion_markers;
        std::map<std::pair<core::PresentationOperationId, std::size_t>,
                 core::MountedCompositionSignal>
            pending_composition_markers;
    };
    std::unique_ptr<RetainedReplacement> m_retained_replacement;
    // The rejected candidate displaced the predecessor's movie media, so it must be leased again
    // before those movies are redelivered.
    bool m_readmit_cinematic_media = false;
    std::vector<core::BackendOperationAcknowledgement> m_backend_facts;
    std::vector<RuntimeStageMotionMarker> m_deferred_motion_markers;
    std::map<std::pair<core::PresentationOperationId, std::size_t>, core::MountedCompositionSignal>
        m_pending_composition_markers;
    std::function<core::PresentationOperationId()> m_allocate_presentation_id;
    std::function<core::AudioOperationId()> m_allocate_audio_id;
    std::optional<core::PresentationOperationId> m_active_text_operation;
    std::optional<core::InputFlowBlockerHandle> m_active_text_line_wait;
    core::ActiveTextPresentationPhase m_active_text_phase =
        core::ActiveTextPresentationPhase::Stable;
    SnapshotBackend m_snapshot_backend;
    std::optional<core::PresentationOperationId> m_reconciling_operation;
    std::optional<core::PresentationOperationId> m_pending_snapshot_operation;
    std::vector<core::PresentationOperationId> m_group_layout_ids;
    std::vector<core::CoordinatedOperationDelivery> m_admission_layout_deliveries;
    std::optional<core::RuntimePresentationSnapshot> m_primed_predecessor_snapshot;
    PresentationTransitionBackend* m_world_transition_backend = nullptr;
    CinematicVideoPlaybackHost* m_cinematic_host = nullptr;
    assets::MandatoryAssetGate* m_mandatory_asset_gate = nullptr;
    std::optional<core::RuntimePresentationSnapshot> m_pending_mandatory_snapshot;
    // The pending snapshot, or one that it replaced before publication, came from a Skip.
    bool m_pending_skip = false;
    std::optional<core::RuntimePresentationSnapshot> m_published_snapshot;
    bool m_hold_mandatory_commit = false;
    std::uint64_t m_locale_transition_generation = 0;
    std::function<void(std::uint64_t)> m_locale_media_transition_backend;
};

} // namespace noveltea

#endif // NOVELTEA_RUNTIME_PRESENTATION_BRIDGE_HPP
