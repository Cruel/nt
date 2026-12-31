#pragma once
#ifndef NOVELTEA_RUNTIME_RUNTIME_SESSION_HPP
#define NOVELTEA_RUNTIME_RUNTIME_SESSION_HPP

#include "noveltea/core/gameplay_pause.hpp"
#include "noveltea/core/line_voice_position.hpp"
#include "noveltea/core/stage_playback.hpp"
#include "noveltea/core/typed_save_slot_id.hpp"
#include "noveltea/runtime/runtime_checkpoint_service.hpp"
#include "noveltea/runtime/runtime_command_types.hpp"
#include "noveltea/runtime/runtime_contracts.hpp"
#include "noveltea/runtime/runtime_profile_progression.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::core {
class CompiledProject;
struct RuntimeInputMessage;
struct SaveState;
class SessionState;
struct SpatialClickability;
class TypedSaveSlotStore;
} // namespace noveltea::core

namespace noveltea::runtime {

class LayoutProfileWriteScope;
class PresentationModelPort;
class PresentationRuntimePort;
class RuntimeCommandGateway;
class ScriptInvocationPort;

class RuntimeSession final {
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

    ~RuntimeSession();
    RuntimeSession(const RuntimeSession&) = delete;
    RuntimeSession& operator=(const RuntimeSession&) = delete;
    RuntimeSession(RuntimeSession&&) noexcept;
    RuntimeSession& operator=(RuntimeSession&&) noexcept;

    [[nodiscard]] core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>
    prepare_rollback_candidate(std::uint64_t entry_id, ScriptInvocationPort& scripts,
                               PresentationRuntimePort& presentation,
                               core::TypedSaveSlotStore& saves) const;
    [[nodiscard]] const RuntimeRollbackHistory::Entry*
    rollback_target(const core::RuntimeInputMessage& input) const noexcept;
    void project_rollback_availability(core::TypedRuntimeUIViewState& view) const;
    [[nodiscard]] std::size_t rollback_depth(bool forward) const noexcept;
    [[nodiscard]] bool rollback_capture_enabled() const noexcept;
    void set_rollback_capture_enabled(bool enabled) noexcept;

    [[nodiscard]] RuntimeDispatchResult dispatch(const core::RuntimeInputMessage& input);
    [[nodiscard]] const core::CompiledProject& compiled_project() const noexcept;
    [[nodiscard]] core::Diagnostics seed_profile_state(const core::ProfileStateSeed&);
    [[nodiscard]] const core::PlayerProfileState& profile_state() const noexcept;
    [[nodiscard]] RuntimeProfileContext replacement_profile_context() const;
    // A host additionally admits the immutable runtime publication and its UI/layout
    // bindings. Graphics-free consumers settle at the RuntimeSession boundary instead.
    void bind_profile_host_admission() noexcept;
    [[nodiscard]] core::Diagnostics settle_profile_host_transaction(bool admitted);
    [[nodiscard]] std::shared_ptr<LayoutProfileWriteScope> begin_layout_profile_event();
    // A successful callback yields a one-shot input, not a durable write.
    // The host router can drop it without leaking the callback's progression.
    [[nodiscard]] std::optional<core::LayoutProfileEventInput>
    finish_layout_profile_event(std::shared_ptr<LayoutProfileWriteScope> scope, bool succeeded,
                                std::vector<core::RuntimeInputMessage>& inputs,
                                bool has_shell_commands, core::Diagnostics& diagnostics);
    [[nodiscard]] core::Diagnostics take_profile_diagnostics();
    bool settle_presentation_publication(core::PresentationOperationId operation, bool admitted);
    bool cancel_pending_presentation_publication();
    [[nodiscard]] RuntimeDispatchResult publish_initial_state();
    [[nodiscard]] RuntimeDispatchResult commit_locale(std::string locale);
    [[nodiscard]] RuntimeDispatchResult reconcile_committed_locale_cues();
    [[nodiscard]] std::string_view runtime_locale() const noexcept;
    [[nodiscard]] core::Result<StageMotionPosition, core::Diagnostics>
    control_stage_playback(const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
                           const PlaybackIdentity* expected, const StageMotionControl* control);
    [[nodiscard]] core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    control_cinematic_playback(const core::CinematicPlaybackFilter& filter,
                               const PlaybackIdentity* expected, const StageMotionControl* control);
    [[nodiscard]] core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    control_cinematic_audio(core::PresentationOperationId operation,
                            const PlaybackIdentity* expected, std::optional<float> volume,
                            std::optional<bool> muted);
    [[nodiscard]] core::PresentationOperationId allocate_presentation_operation_id() noexcept;
    [[nodiscard]] core::AudioOperationId allocate_audio_operation_id() noexcept;
    [[nodiscard]] const core::SessionState& presentation_state() const noexcept;
    struct ActiveSynchronizedLineVoice {
        core::DialogueCueId cue_id;
        core::AudioOperationId operation;
        bool covers_line = false;
        bool wait_for_completion = false;
        std::size_t queued_count = 0;
        std::optional<core::DialogueCueId> next_cue_id = std::nullopt;

        bool operator==(const ActiveSynchronizedLineVoice&) const = default;
    };

    [[nodiscard]] std::optional<core::SeenContentId> current_text_identity() const;
    [[nodiscard]] std::span<const core::AudioOperationId> current_line_voice_operations() const;
    [[nodiscard]] std::optional<ActiveSynchronizedLineVoice> active_synchronized_line_voice() const;
    [[nodiscard]] bool has_queued_line_voice_operations() const noexcept;
    [[nodiscard]] const RuntimeCheckpointService& checkpoint_service() const noexcept;
    [[nodiscard]] std::vector<core::CheckpointSaveOutcome> take_checkpoint_save_outcomes();
    [[nodiscard]] std::optional<core::CheckpointThumbnailCaptureRequest>
    pending_checkpoint_thumbnail_capture() const noexcept;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    attach_checkpoint_thumbnail(const core::CheckpointThumbnailCaptureRequest& request,
                                core::SaveCheckpointThumbnail thumbnail);
    [[nodiscard]] bool discard_checkpoint_thumbnail_capture(
        const core::CheckpointThumbnailCaptureRequest& request) noexcept;
    [[nodiscard]] std::size_t pending_command_count() const noexcept;
    [[nodiscard]] RuntimeCommandGateway& gateway() noexcept;
    [[nodiscard]] const RuntimeCommandGateway& gateway() const noexcept;

    [[nodiscard]] core::SpatialClickability
    spatial_clickability(const core::compiled::ResolvedHotspotTarget& target) const;

    [[nodiscard]] bool explicit_gameplay_paused() const noexcept;
    [[nodiscard]] bool controller_snapshot_settled() const noexcept;
    [[nodiscard]] std::uint64_t presentation_rollback_serial() const noexcept;
    [[nodiscard]] bool controller_replay_active() const noexcept;
    [[nodiscard]] bool audio_replay_active() const noexcept;
    [[nodiscard]] const std::vector<core::RecordedControllerBatch>&
    recorded_controller_batches() const noexcept;
    [[nodiscard]] std::size_t controller_replay_position() const noexcept;
    [[nodiscard]] const std::vector<core::RecordedStageActivityOutcome>&
    recorded_stage_activity_outcomes() const noexcept;
    [[nodiscard]] const std::vector<core::RecordedAudioSeekReceipt>&
    recorded_audio_seek_receipts() const noexcept;
    [[nodiscard]] const std::vector<core::RecordedAudioBoundary>&
    recorded_audio_boundaries() const noexcept;
    void set_effective_gameplay_pause(core::EffectiveGameplayPause pause) noexcept;
    // The host's live sample for temporary Expression spans. It never advances reveal, reaches
    // saved state or applies during audio Replay. An empty value returns to the reveal position.
    void set_line_voice_position(std::optional<core::LineVoicePosition> position);
    [[nodiscard]] std::vector<CinematicControlCommand> take_cinematic_controls();

private:
    struct Impl;
    explicit RuntimeSession(std::unique_ptr<Impl> impl) noexcept;

    std::unique_ptr<Impl> m_impl;
};

} // namespace noveltea::runtime

#endif // NOVELTEA_RUNTIME_RUNTIME_SESSION_HPP
