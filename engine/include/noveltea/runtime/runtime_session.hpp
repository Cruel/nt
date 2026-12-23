#pragma once

#include "noveltea/core/runtime_messages.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/stage_motion.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "noveltea/runtime/runtime_commands.hpp"
#include "noveltea/runtime/runtime_contracts.hpp"
#include "noveltea/runtime/runtime_ports.hpp"
#include "noveltea/runtime/runtime_profile_progression.hpp"
#include "noveltea/runtime/runtime_checkpoint_service.hpp"

#include <cstddef>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace noveltea::runtime {

class RuntimeExecutor;

class RuntimeSession final : private RuntimeCommandGatewayServices {
public:
    using MotionDurationLookup = std::function<std::optional<std::uint64_t>(
        const core::AnimationId&, const core::AnimationMotionId&, std::string_view)>;
    using VideoDurationLookup =
        std::function<std::optional<std::uint64_t>(const core::AssetId&, std::string_view)>;
    // RuntimeSession is confined to the thread that constructs it. Platform/backend work returns
    // through later typed inputs; callbacks must never mutate the session directly.
    [[nodiscard]] static core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>
    create(const core::CompiledProject& project, ScriptInvocationPort& scripts,
           PresentationModelPort& presentation_model, PresentationRuntimePort& presentation,
           core::TypedSaveSlotStore& saves, std::string runtime_locale = {},
           RuntimeBudgetConfiguration runtime_budget = {},
           MotionDurationLookup motion_duration_lookup = {}, RuntimeProfileContext profile = {},
           VideoDurationLookup video_duration_lookup = {});
    [[nodiscard]] static core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>
    restore(const core::CompiledProject& project, ScriptInvocationPort& scripts,
            PresentationModelPort& presentation_model, PresentationRuntimePort& presentation,
            core::TypedSaveSlotStore& saves, core::TypedSaveSlotId slot,
            std::string runtime_locale = {}, RuntimeBudgetConfiguration runtime_budget = {},
            MotionDurationLookup motion_duration_lookup = {}, RuntimeProfileContext profile = {},
            VideoDurationLookup video_duration_lookup = {});
    // The caller owns a fresh Project script VM and candidate presentation ports.
    [[nodiscard]] static core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>
    restore_structured(const core::CompiledProject& project, ScriptInvocationPort& scripts,
                       PresentationModelPort& presentation_model,
                       PresentationRuntimePort& presentation, core::TypedSaveSlotStore& saves,
                       core::SaveState save, std::string runtime_locale = {},
                       RuntimeBudgetConfiguration runtime_budget = {},
                       MotionDurationLookup motion_duration_lookup = {},
                       RuntimeProfileContext profile = {},
                       VideoDurationLookup video_duration_lookup = {});
    ~RuntimeSession() override;
    [[nodiscard]] core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>
    prepare_rollback_candidate(std::uint64_t entry_id, ScriptInvocationPort& scripts,
                               PresentationRuntimePort& presentation,
                               core::TypedSaveSlotStore& saves) const;
    [[nodiscard]] const RuntimeRollbackHistory::Entry*
    rollback_target(const core::RuntimeInputMessage& input) const noexcept;
    void project_rollback_availability(core::TypedRuntimeUIViewState& view) const;
    [[nodiscard]] std::size_t rollback_depth(bool forward) const noexcept;
    [[nodiscard]] bool rollback_capture_enabled() const noexcept
    {
        return m_runtime_budget.capture_rollback && m_project.settings().rollback.enabled;
    }
    void set_rollback_capture_enabled(bool enabled) noexcept
    {
        m_runtime_budget.capture_rollback = enabled;
        if (!enabled)
            m_checkpoint_service.block_rollback();
    }

    [[nodiscard]] RuntimeDispatchResult dispatch(const core::RuntimeInputMessage& input);
    [[nodiscard]] const core::CompiledProject& compiled_project() const noexcept
    {
        return m_project;
    }
    [[nodiscard]] core::Diagnostics seed_profile_state(const core::ProfileStateSeed&);
    [[nodiscard]] const core::PlayerProfileState& profile_state() const noexcept
    {
        return m_profile.accepted_state();
    }
    [[nodiscard]] RuntimeProfileContext replacement_profile_context() const
    {
        return m_profile.replacement_context();
    }
    // A host additionally admits the immutable runtime publication and its UI/layout
    // bindings. Graphics-free consumers settle at the RuntimeSession boundary instead.
    void bind_profile_host_admission() noexcept { m_profile_host_admission = true; }
    [[nodiscard]] core::Diagnostics settle_profile_host_transaction(bool admitted);
    [[nodiscard]] std::shared_ptr<LayoutProfileWriteScope> begin_layout_profile_event();
    // A successful callback yields a one-shot input, not a durable write.
    // The host router can drop it without leaking the callback's progression.
    [[nodiscard]] std::optional<core::LayoutProfileEventInput>
    finish_layout_profile_event(std::shared_ptr<LayoutProfileWriteScope> scope, bool succeeded,
                                std::vector<core::RuntimeInputMessage>& inputs,
                                bool has_shell_commands, core::Diagnostics& diagnostics);
    [[nodiscard]] core::Diagnostics take_profile_diagnostics()
    {
        return std::exchange(m_profile_diagnostics, {});
    }
    bool settle_presentation_publication(core::PresentationOperationId operation, bool admitted);
    bool cancel_pending_presentation_publication();
    [[nodiscard]] RuntimeDispatchResult publish_initial_state();
    [[nodiscard]] RuntimeDispatchResult commit_locale(std::string locale);
    [[nodiscard]] RuntimeDispatchResult reconcile_committed_locale_cues();
    [[nodiscard]] std::string_view runtime_locale() const noexcept { return m_runtime_locale; }
    [[nodiscard]] core::Result<StageMotionPosition, core::Diagnostics>
    control_stage_playback(const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
                           const PlaybackIdentity* expected, const StageMotionControl* control)
    {
        return stage_playback(key, occurrence, expected, control);
    }
    [[nodiscard]] core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    control_cinematic_playback(const core::CinematicPlaybackFilter& filter,
                               const PlaybackIdentity* expected, const StageMotionControl* control)
    {
        return cinematic_playback(filter, expected, control);
    }
    [[nodiscard]] core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    control_cinematic_audio(core::PresentationOperationId operation,
                            const PlaybackIdentity* expected, std::optional<float> volume,
                            std::optional<bool> muted)
    {
        return cinematic_audio_control(operation, expected, volume, muted);
    }
    [[nodiscard]] core::PresentationOperationId allocate_presentation_operation_id() noexcept
    {
        assert_owner_thread();
        return core::PresentationOperationId::from_number(m_next_presentation_id++);
    }
    [[nodiscard]] core::AudioOperationId allocate_audio_operation_id() noexcept
    {
        assert_owner_thread();
        return core::AudioOperationId::from_number(m_next_audio_id++);
    }
    [[nodiscard]] const core::SessionState& presentation_state() const noexcept;
    [[nodiscard]] std::optional<core::SeenContentId> current_text_identity() const;
    [[nodiscard]] std::span<const core::AudioOperationId> current_line_voice_operations() const;
    [[nodiscard]] const RuntimeCheckpointService& checkpoint_service() const noexcept
    {
        assert_owner_thread();
        return m_checkpoint_service;
    }
    [[nodiscard]] std::vector<core::CheckpointSaveOutcome> take_checkpoint_save_outcomes()
    {
        assert_owner_thread();
        return m_checkpoint_service.take_completed_save_outcomes();
    }
    [[nodiscard]] std::optional<core::CheckpointThumbnailCaptureRequest>
    pending_checkpoint_thumbnail_capture() const noexcept
    {
        assert_owner_thread();
        return m_checkpoint_service.pending_thumbnail_capture();
    }
    [[nodiscard]] core::Result<void, core::Diagnostics>
    attach_checkpoint_thumbnail(const core::CheckpointThumbnailCaptureRequest& request,
                                core::SaveCheckpointThumbnail thumbnail)
    {
        assert_owner_thread();
        return m_checkpoint_service.attach_thumbnail(request, std::move(thumbnail));
    }
    [[nodiscard]] bool discard_checkpoint_thumbnail_capture(
        const core::CheckpointThumbnailCaptureRequest& request) noexcept
    {
        assert_owner_thread();
        return m_checkpoint_service.discard_thumbnail_capture(request);
    }
    [[nodiscard]] std::size_t pending_command_count() const noexcept;
    [[nodiscard]] RuntimeCommandGateway& gateway() noexcept;
    [[nodiscard]] const RuntimeCommandGateway& gateway() const noexcept;

    [[nodiscard]] core::SpatialClickability
    spatial_clickability(const core::compiled::ResolvedHotspotTarget& target) const;

    [[nodiscard]] bool explicit_gameplay_paused() const noexcept;
    [[nodiscard]] bool controller_snapshot_settled() const noexcept;
    [[nodiscard]] std::uint64_t presentation_rollback_serial() const noexcept;
    [[nodiscard]] bool controller_replay_active() const noexcept { return m_controller_replay; }
    [[nodiscard]] bool audio_replay_active() const noexcept { return m_audio_replay_active; }
    [[nodiscard]] const std::vector<core::RecordedControllerBatch>&
    recorded_controller_batches() const noexcept
    {
        return m_recorded_controller_batches;
    }
    [[nodiscard]] std::size_t controller_replay_position() const noexcept
    {
        return m_controller_replay_position;
    }
    [[nodiscard]] const std::vector<core::RecordedStageActivityOutcome>&
    recorded_stage_activity_outcomes() const noexcept
    {
        return m_recorded_stage_activity_outcomes;
    }
    [[nodiscard]] const std::vector<core::RecordedAudioSeekReceipt>&
    recorded_audio_seek_receipts() const noexcept
    {
        return m_recorded_audio_seek_receipts;
    }
    [[nodiscard]] const std::vector<core::RecordedAudioBoundary>&
    recorded_audio_boundaries() const noexcept
    {
        return m_recorded_audio_boundaries;
    }
    void set_effective_gameplay_pause(core::EffectiveGameplayPause pause) noexcept;
    [[nodiscard]] std::vector<CinematicControlCommand> take_cinematic_controls();

private:
    [[nodiscard]] static core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>
    restore_candidate(const core::CompiledProject& project, ScriptInvocationPort& scripts,
                      PresentationModelPort& presentation_model,
                      PresentationRuntimePort& presentation, core::TypedSaveSlotStore& saves,
                      core::SaveState save, std::string encoded_save,
                      std::optional<core::SaveCheckpointMetadata> metadata,
                      std::optional<core::SaveCheckpointThumbnail> thumbnail,
                      std::string runtime_locale, RuntimeBudgetConfiguration runtime_budget,
                      MotionDurationLookup motion_duration_lookup, RuntimeProfileContext profile,
                      VideoDurationLookup video_duration_lookup = {});
    [[nodiscard]] bool logical_stage_sample_settled() const;
    struct PredictionRequirementsCache {
        FlowPredictionContext discovery_context;
        std::optional<ActiveScenePredictionRoot> active_scene;
        std::optional<ActiveDialoguePredictionRoot> active_dialogue;
        std::optional<ResidentRoomPredictionRoot> resident_room;
        FlowPredictionContextRequirements shared;
        FlowPredictionContextRequirements invocation;
    };

    struct WorkResult {
        RuntimeInputDisposition disposition = RuntimeInputDisposition::Handled;
        std::vector<RuntimeEvent> events;
        std::vector<core::RuntimeObservation> observations;
        core::Diagnostics diagnostics;
    };
    struct LayoutProfileWork {
        std::weak_ptr<const core::LayoutProfileEventToken> token;
        core::PlayerProfileState base;
        std::vector<LayoutProfileMutation> mutations;
        std::vector<core::RuntimeInputMessage> inputs;
        std::vector<DeferredRuntimeCommandRequest> commands;
    };
    [[nodiscard]] bool layout_profile_event_ready() const noexcept;
    void apply_layout_profile_event(const core::LayoutProfileEventInput&, WorkResult&);

    struct PendingPresentationCompletion {
        core::PresentationOperationId operation;
        core::FlowFrameId owner;
        core::PresentationFlowBlockerHandle completion;
        bool room_navigation = false;
        std::optional<core::AssetId> cinematic_video = std::nullopt;
        std::optional<core::ScriptInvocationHandle> script = std::nullopt;
        bool wait_detached = false;
    };

    struct PendingOperationPublication {
        core::PresentationOperationId operation;
        std::optional<RuntimePublication> previous;
        std::optional<core::StageOccurrences> previous_stages;
        std::optional<PendingPresentationCompletion> previous_completion;
        std::optional<core::CheckpointRuntimeObservation> previous_checkpoint_observation;
        bool composition_cut = false;
        bool room_navigation = false;
        bool rollback_barrier = false;
        bool rollback_divergence = false;
    };

    struct ControllerReplayLineage {
        std::map<core::StageOccurrenceId, core::StageOccurrenceId> nodes;
        std::map<core::PresentationOwner, core::PresentationOwner> owners;
    };
    struct CommandBuilderState {
        core::CommandBuilderOccurrenceId occurrence;
        std::uint64_t capture_revision = 0;
        std::optional<core::compiled::InteractionSubject> captured_subject;
        std::vector<core::compiled::InteractionSubject> captured_subjects;
        std::vector<core::compiled::InteractionSubject> watched_subjects;
        std::optional<core::RoomId> room;
    };
    struct ControllerLayoutFade {
        core::MountedLayoutPresentationKey target;
        core::PresentationOwner owner;
        std::chrono::milliseconds duration;
        bool skippable;
    };
    struct PendingControllerRecording {
        core::ControllerCommandBatchInput input;
        std::size_t step_index;
        bool recording;
        std::optional<ControllerReplayLineage> replay_lineage = std::nullopt;
        struct FeatureSelection {
            std::vector<core::compiled::InteractionSubject> subjects;
            bool menu_open;
            std::optional<core::TriggerContext> context;
            std::optional<core::LayoutPresentationParent> parent;
        };
        std::optional<FeatureSelection> previous_selection = std::nullopt;
        std::optional<CommandBuilderState> previous_builder = std::nullopt;
        std::vector<ControllerLayoutFade> layout_fades = {};
        struct Audio {
            core::ControllerAudioCommand command;
            core::PresentationOwner owner;
        };
        std::vector<Audio> audio = {};
    };
    [[nodiscard]] core::Result<core::ControllerCommandBatchInput, core::Diagnostics>
    rebind_controller_replay(const core::ControllerCommandBatchInput& batch,
                             ControllerReplayLineage& lineage) const;
    void finish_controller_recording(bool accepted);

    struct SceneEventPresentationOperation {
        core::FlowFrameId owner;
        core::SceneId scene;
        core::SceneStepId event;
        core::PresentationOperationId operation;
    };
    struct SceneEventAudioOperation {
        core::FlowFrameId owner;
        core::SceneId scene;
        core::SceneStepId event;
        core::AudioOperationId operation;
    };
    struct StagePlaybackTarget {
        core::StageNodeKey key;
        core::StageOccurrenceId occurrence;
    };
    struct CinematicPlaybackTarget {
        core::PresentationOperationId operation;
    };
    using PlaybackTarget = std::variant<StagePlaybackTarget, CinematicPlaybackTarget>;
    struct ActivePlaybackWait {
        PlaybackTarget target;
        std::weak_ptr<const PlaybackIdentity> identity;
        const PlaybackIdentity* identity_ptr = nullptr;
        PlaybackWaitSpec spec;
        double target_time_ms = 0.0;
        double base_marker_ms = 0.0;
        std::uint64_t start_loop_count = 0;
        core::FlowFrameId owner;
        std::optional<core::PresentationFlowBlockerHandle> scene_blocker = std::nullopt;
        std::optional<core::ScriptInvocationHandle> script_handle = std::nullopt;
    };
    struct PlaybackSubscription {
        std::uint64_t id = 0;
        PlaybackTarget target;
        std::weak_ptr<const PlaybackIdentity> identity;
        const PlaybackIdentity* identity_ptr = nullptr;
        PlaybackEventKind event = PlaybackEventKind::Start;
        std::optional<std::string> marker_filter = std::nullopt;
        core::PresentationOwner owner;
        std::string owner_label;
    };
    struct PlaybackInstanceTracker {
        PlaybackTarget target;
        std::weak_ptr<const PlaybackIdentity> identity;
        const PlaybackIdentity* identity_ptr = nullptr;
        StageMotionPosition last_pos;
        bool failed = false;
    };
    struct StagedCinematicState {
        core::PresentationOperationId operation;
        core::PresentationOwner owner;
        core::AssetId video;
        StageMotionPosition position;
        float volume = 1.0F;
        bool muted = false;
        std::vector<StageMotionControl> controls;
    };

    struct DialogueCueWait {
        core::FlowFrameId frame;
        core::DialogueId dialogue;
        core::DialogueSegmentId segment;
        double target_progress = 0.0;
        bool skipping = false;
        std::optional<std::size_t> page = std::nullopt;
    };
    struct DialogueAudioWait : DialogueCueWait {
        core::AudioFlowBlockerHandle completion;
    };
    struct DialoguePresentationWait : DialogueCueWait {
        core::PresentationFlowBlockerHandle completion;
    };

    struct RoomDescriptionVisit {
        core::RoomId room;
        std::uint64_t visits = 0;

        auto operator<=>(const RoomDescriptionVisit&) const = default;
    };

    RuntimeSession(const core::CompiledProject& project, ScriptInvocationPort& scripts,
                   PresentationModelPort& presentation_model, PresentationRuntimePort& presentation,
                   core::TypedSaveSlotStore& saves, std::unique_ptr<RuntimeExecutor> executor,
                   std::string runtime_locale, RuntimeBudgetConfiguration runtime_budget,
                   MotionDurationLookup motion_duration_lookup, RuntimeProfileContext profile,
                   VideoDurationLookup video_duration_lookup = {}) noexcept;

    [[nodiscard]] WorkResult apply_input(const core::RuntimeInputMessage& input,
                                         bool scripted = false);
    [[nodiscard]] core::Diagnostics settle_transaction(bool capture_rollback = true);
    [[nodiscard]] std::optional<core::SeenContentId> advancing_text_identity(bool skipping) const;
    void project_publication(WorkResult& work, RuntimeDispatchResult& result);
    [[nodiscard]] FlowPredictionContext
    build_prediction_context(const FlowPredictionContext& navigation_context,
                             const std::optional<ActiveScenePredictionRoot>& active_scene,
                             const std::optional<ActiveDialoguePredictionRoot>& active_dialogue,
                             const std::optional<ResidentRoomPredictionRoot>& resident_room);
    [[nodiscard]] core::Result<PresentationAcceptance, core::Diagnostics>
    accept_presentation(const core::PresentationOperation& operation);
    [[nodiscard]] core::Result<PresentationAcceptance, core::Diagnostics>
    accept_audio(const core::AudioOperation& operation);

    [[nodiscard]] core::Diagnostics run_kernel(std::vector<RuntimeEvent>& events,
                                               std::vector<core::RuntimeObservation>& observations,
                                               bool fast_forward = false);
    [[nodiscard]] core::Diagnostics
    run_kernel_once(std::vector<RuntimeEvent>& events,
                    std::vector<core::RuntimeObservation>& observations, bool fast_forward = false);
    void collect_runtime_actions(core::Diagnostics& diagnostics);
    void stage_gateway_events();
    void drain_pending_events(std::vector<RuntimeEvent>& events);
    void drain_deferred_commands(std::vector<RuntimeEvent>& events,
                                 std::vector<core::RuntimeObservation>& observations,
                                 core::Diagnostics& diagnostics);
    [[nodiscard]] core::Diagnostics start_detached_scene(const StartDetachedSceneCommand& command,
                                                         const RuntimeSourceContext& source);
    void run_detached_flows(std::vector<RuntimeEvent>& events,
                            std::vector<core::RuntimeObservation>& observations,
                            core::Diagnostics& diagnostics,
                            std::chrono::milliseconds elapsed = std::chrono::milliseconds{0});
    void stage_spatial_cut(core::SessionState source_state);
    [[nodiscard]] core::Diagnostics execute_deferred_command(const DeferredRuntimeCommand& command);
    [[nodiscard]] bool
    source_owner_is_current(const DeferredRuntimeCommand& command) const noexcept;
    void attach_command_context(core::Diagnostics& diagnostics,
                                const DeferredRuntimeCommand& command) const;
    [[nodiscard]] core::Diagnostics
    complete_presentation(core::PresentationOperationId operation, const core::FlowFrameId& owner,
                          const core::PresentationFlowBlockerHandle& completion, bool cancel,
                          std::optional<core::Diagnostic> failure = std::nullopt,
                          std::optional<PlaybackWaitOutcomeKind> outcome = std::nullopt);
    void poll_playback_waits(core::Diagnostics& diagnostics);
    bool skip_active_playback_wait(core::Diagnostics& diagnostics);
    void cancel_all_playback_waits(PlaybackWaitOutcomeKind outcome, core::Diagnostics& diagnostics);
    void resolve_playback_waits_for_identity(const PlaybackIdentity* identity,
                                             PlaybackWaitOutcomeKind outcome,
                                             std::optional<core::Diagnostic> failure,
                                             core::Diagnostics& diagnostics);
    void resolve_playback_wait(ActivePlaybackWait wait, PlaybackWaitOutcomeKind outcome,
                               std::optional<core::Diagnostic> failure,
                               core::Diagnostics& diagnostics);
    void clear_playback_subscriptions() noexcept;
    void prune_playback_subscriptions() noexcept;
    void dispatch_playback_events(const PlaybackIdentity* identity,
                                  std::vector<PlaybackEventPayload> events,
                                  core::Diagnostics& diagnostics);
    void poll_playback_subscriptions(core::Diagnostics& diagnostics);
    void poll_cinematic_terminals(core::Diagnostics& diagnostics);
    [[nodiscard]] core::Result<StageMotionPosition, core::Diagnostics>
    query_playback_target(const PlaybackTarget& target, const PlaybackIdentity* expected);
    void detach_blocking_cinematic_wait(core::PresentationOperationId operation,
                                        PlaybackWaitOutcomeKind outcome);
    [[nodiscard]] bool
    has_blocking_cinematic_completion_wait(core::PresentationOperationId operation) const noexcept;
    void finalize_cinematic_operation_waits_and_subs(core::PresentationOperationId operation,
                                                     PlaybackWaitOutcomeKind outcome,
                                                     std::optional<core::Diagnostic> failure,
                                                     core::Diagnostics& diagnostics);
    [[nodiscard]] bool
    presentation_owner_alive(const core::PresentationOwner& owner) const noexcept;
    [[nodiscard]] bool flow_owner_alive(const core::FlowFrameId& owner) const noexcept;
    [[nodiscard]] core::Diagnostics complete_audio(core::AudioOperationId operation,
                                                   const core::FlowFrameId& owner,
                                                   const core::AudioCompletionHandle& completion,
                                                   bool cancel);
    [[nodiscard]] core::Diagnostics
    advance_dialogue_reveal(const core::AdvanceDialogueRevealInput& input);
    void drain_script_inputs(std::vector<RuntimeEvent>& events,
                             std::vector<core::RuntimeObservation>& observations,
                             core::Diagnostics& diagnostics);
    [[nodiscard]] core::Diagnostic diagnostic(std::string code, std::string message) const;
    [[nodiscard]] core::Diagnostics
    capture_command_builder_subject(const core::compiled::InteractionSubject& subject);
    void record_structural_mutation() noexcept;
    void record_time_mutation(std::chrono::milliseconds elapsed) noexcept;
    void invalidate_kernel(ScriptCancellationReason reason) noexcept;
    [[nodiscard]] bool
    scene_event_dependency_pending(const core::FlowFrameId& owner, const core::SceneId& scene,
                                   const core::SceneStepId& event) const noexcept;
    [[nodiscard]] bool
    scene_event_presentation_operation_active(const core::FlowFrameId& owner,
                                              const core::SceneId& scene,
                                              const core::SceneStepId& event) const noexcept;
    [[nodiscard]] bool
    scene_event_audio_operation_active(const core::FlowFrameId& owner, const core::SceneId& scene,
                                       const core::SceneStepId& event) const noexcept;
    void record_scene_event_presentation_operation(core::PresentationOperationId operation);
    void prune_scene_event_presentation_operations();
    void record_active_cinematic(const core::PlayVideoOperation& operation);
    void sample_active_cinematics();
    // Starts restored cinematics as fresh operations. Media that is no longer available drops
    // its cinematic with a warning instead of stranding the restored Flow.
    void admit_restored_cinematics(const core::PresentationRevisionBinding& revisions,
                                   core::Diagnostics& diagnostics);
    void assert_owner_thread() const noexcept;

    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_motion(MotionRequest request) override;
    [[nodiscard]] core::Result<PlayVideoStarted, core::Diagnostics>
    request_play_video(PlayVideoRequest request) override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_cinematic_control(CinematicControlCommand command) override;
    [[nodiscard]] std::optional<PlayVideoOutcome> take_last_play_video_outcome() override;
    [[nodiscard]] core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_playback(const core::CinematicPlaybackFilter& filter,
                       const PlaybackIdentity* expected,
                       const StageMotionControl* control) override;
    [[nodiscard]] core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_audio_control(core::PresentationOperationId operation,
                            const PlaybackIdentity* expected, std::optional<float> volume,
                            std::optional<bool> muted) override;
    [[nodiscard]] core::Result<bool, core::Diagnostics> validate_cinematic_playback_wait(
        core::PresentationOperationId operation, const PlaybackIdentity* expected,
        const StageMotionControl* control, const PlaybackWaitSpec& wait) override;
    [[nodiscard]] core::Result<bool, core::Diagnostics> register_cinematic_playback_wait(
        core::PresentationOperationId operation, const PlaybackIdentity* expected,
        const PlaybackWaitSpec& wait,
        std::optional<core::PresentationFlowCompletion> completion) override;
    [[nodiscard]] core::Result<std::uint64_t, core::Diagnostics> subscribe_cinematic_playback(
        core::PresentationOperationId operation, const PlaybackIdentity* expected,
        const core::PresentationOwner& subscription_owner, PlaybackEventKind event,
        std::optional<std::string> marker_filter) override;
    [[nodiscard]] std::optional<core::PresentationOperationId>
    scene_video_event_operation(const core::FlowFrameId& owner, const core::SceneId& scene,
                                const core::SceneStepId& event) const noexcept override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_audio(core::compiled::AudioAction action, core::compiled::AudioPurpose purpose,
                  std::optional<core::AssetId> asset, std::chrono::milliseconds fade, double gain,
                  double pan, bool await_completion, core::compiled::AudioCausality causality,
                  core::compiled::AudioPausePolicy pause_policy,
                  core::compiled::AudioSkipBehavior skip_behavior,
                  std::optional<std::uint64_t> start_ms, std::optional<core::CharacterId> speaker,
                  bool speech_sync, bool duck) override;
    [[nodiscard]] core::Result<std::size_t, core::Diagnostics>
    seek_audio(core::AudioSeekTarget target, std::uint64_t time_ms) override;
    core::Result<StageMotionPosition, core::Diagnostics>
    stage_playback(const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
                   const PlaybackIdentity* expected, const StageMotionControl* control) override;
    core::Result<bool, core::Diagnostics>
    validate_stage_playback_wait(const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
                                 const PlaybackIdentity* expected,
                                 const StageMotionControl* control,
                                 const PlaybackWaitSpec& wait) override;
    core::Result<bool, core::Diagnostics> register_stage_playback_wait(
        const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
        const PlaybackIdentity* expected, const PlaybackWaitSpec& wait,
        std::optional<core::PresentationFlowCompletion> completion) override;
    std::optional<PlayVideoOutcome> take_last_playback_wait_outcome() override;
    [[nodiscard]] core::Result<std::uint64_t, core::Diagnostics> subscribe_stage_playback(
        const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
        const PlaybackIdentity* expected, const core::PresentationOwner& subscription_owner,
        PlaybackEventKind event, std::optional<std::string> marker_filter) override;
    [[nodiscard]] bool unsubscribe_stage_playback(std::uint64_t subscription_id) override;
    [[nodiscard]] const core::StageSnapshot& controller_stage_snapshot() const noexcept override
    {
        return m_stage_occurrences.snapshot();
    }
    [[nodiscard]] std::shared_ptr<const core::ModelPoseInputs>
    model_playback_source(const core::StageNodeKey& key) const override;
    [[nodiscard]] const core::TypedRuntimeUIViewState& current_view() const noexcept override
    {
        return m_script_view;
    }
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor(std::string name) override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor_image(core::AssetId asset, std::optional<std::uint32_t> hotspot_x,
                              std::optional<std::uint32_t> hotspot_y) override;
    [[nodiscard]] core::Result<void, core::Diagnostics> clear_gameplay_cursor() override;
    void queue_input(core::RuntimeInputMessage input) override;
    [[nodiscard]] core::Result<InteractableVisibilityObservation, core::Diagnostics>
    interactable_visibility(const core::InteractableInstanceId& interactable) const override;
    void commit_logical_stage_sample();

    const core::CompiledProject& m_project;
    RuntimeProfileProgression m_profile;
    core::Diagnostics m_profile_diagnostics;
    bool m_profile_host_admission = false;
    std::shared_ptr<LayoutProfileWriteScope> m_layout_profile_scope;
    std::vector<LayoutProfileWork> m_layout_profile_work;
    MotionDurationLookup m_motion_duration_lookup;
    VideoDurationLookup m_video_duration_lookup;
    std::optional<PlayVideoOutcome> m_last_play_video_outcome;
    std::optional<PlayVideoOutcome> m_last_playback_wait_outcome;
    std::vector<ActivePlaybackWait> m_active_playback_waits;
    std::vector<PlaybackSubscription> m_playback_subscriptions;
    std::vector<PlaybackInstanceTracker> m_playback_trackers;
    std::optional<StagedCinematicState> m_staged_cinematic;
    std::uint64_t m_next_playback_subscription_id = 1;
    std::size_t m_playback_callback_depth = 0;
    std::vector<CinematicControlCommand> m_pending_cinematic_controls;
    ScriptInvocationPort& m_scripts;
    PresentationModelPort& m_presentation_model;
    PresentationRuntimePort& m_presentation;
    RuntimeCheckpointService m_checkpoint_service;
    MutationImpactJournal m_transaction_impacts;
    bool m_transaction_snap_audio_filters = false;
    std::chrono::milliseconds m_transaction_elapsed{0};
    RuntimeBudgetOutcome m_transaction_budget_outcome;
    bool m_dispatch_active = false;
    bool m_activity_preentry_boundary = false;
    bool m_rollback_activity_hold = false;
    bool m_force_publication = false;
    std::optional<RuntimePublication> m_current_publication;
    core::LogicalStageMotionClock m_logical_clock;
    core::LogicalStageMotionClock m_committed_stage_clock;
    core::LogicalStageMotionTimeline m_logical_stage_motion;
    std::shared_ptr<const core::StageSnapshot> m_logical_stage_snapshot;
    core::StageOccurrences m_stage_occurrences;
    std::optional<PendingOperationPublication> m_pending_operation_publication;
    std::optional<PredictionRequirementsCache> m_prediction_requirements;
    RuntimePublicationRevision m_next_publication_revision =
        *RuntimePublicationRevision::from_number(1);
    std::unique_ptr<RuntimeExecutor> m_kernel;
    core::TypedRuntimeUIViewState m_script_view;
    std::vector<core::RuntimeInputMessage> m_script_inputs;
    std::optional<core::RuntimeInputMessage> m_session_replacement_request;
    bool m_draining_script_inputs = false;
    RuntimeBudgetConfiguration m_runtime_budget;
    bool m_draining_deferred_commands = false;
    bool m_running_detached_flows = false;
    std::string m_runtime_locale;
    std::optional<core::AdvanceDialogueRevealInput> m_pending_locale_cue_reconciliation;
    bool m_running = false;
    bool m_playback = false;
    bool m_controller_replay = false;
    std::size_t m_controller_replay_position = 0;
    ControllerReplayLineage m_controller_replay_lineage;
    std::vector<core::RecordedControllerBatch> m_recorded_controller_batches;
    std::vector<core::RecordedStageActivityOutcome> m_recorded_stage_activity_outcomes;
    std::size_t m_activity_replay_position = 0;
    std::optional<PendingControllerRecording> m_pending_controller_recording;
    core::EffectiveGameplayPause m_effective_gameplay_pause;
    std::size_t m_playback_step = 0;
    std::vector<core::compiled::InteractionSubject> m_selection;
    bool m_verb_menu_open = false;
    std::optional<core::TriggerContext> m_interaction_trigger_context;
    std::optional<core::LayoutPresentationParent> m_interaction_presentation_parent;
    std::optional<CommandBuilderState> m_command_builder;
    std::uint64_t m_next_command_builder_occurrence = 1;
    std::optional<RoomDescriptionVisit> m_room_description_visit;
    bool m_room_description_visible = false;
    std::optional<PendingPresentationCompletion> m_pending_presentation;
    std::vector<SceneEventPresentationOperation> m_scene_event_presentation_operations;
    std::vector<SceneEventAudioOperation> m_scene_event_audio_operations;
    std::optional<core::AudioOperation> m_pending_audio;
    std::optional<DialogueAudioWait> m_dialogue_audio_wait;
    std::optional<core::InputFlowBlockerHandle> m_line_voice_wait;
    std::vector<core::AudioOperationId> m_line_voice_operations;
    std::optional<DialoguePresentationWait> m_dialogue_presentation_wait;
    // Continue crossing cues (or the original advance/skip) after a filter cut
    // has been admitted. Rejected cuts restore the cue cursor and discard this.
    std::optional<core::RuntimeInputMessage> m_dialogue_filter_resume;
    std::vector<RuntimeEvent> m_pending_events;
    std::uint64_t m_next_presentation_id = 1;
    std::uint64_t m_next_audio_id = 1;
    std::uint64_t m_next_audio_seek_generation = 1;
    std::vector<core::RecordedAudioSeekReceipt> m_recorded_audio_seek_receipts;
    struct AudioReplayLineage {
        core::AudioReplayOperationKey key;
        core::AudioOperationId operation;
    };
    void reset_audio_replay_lineage();
    void track_audio_replay_operation(const core::AudioOperation& operation);
    void record_audio_boundary(core::AudioOperationId operation,
                               core::AudioBoundaryOutcome outcome);
    [[nodiscard]] core::Diagnostics
    replay_audio_boundary(const core::ReplayAudioBoundaryInput& input);
    std::vector<AudioReplayLineage> m_audio_replay_lineage;
    std::vector<core::RecordedAudioBoundary> m_recorded_audio_boundaries;
    std::size_t m_next_audio_replay_ordinal = 0;
    std::size_t m_audio_boundary_replay_position = 0;
    bool m_audio_replay_active = false;
    std::size_t m_audio_seek_replay_position = 0;
    std::optional<core::CheckpointRuntimeObservation> m_last_checkpoint_observation;
    std::thread::id m_owner_thread;
};

} // namespace noveltea::runtime
