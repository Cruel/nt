#pragma once

#include "noveltea/core/checkpoint_contracts.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/save_state.hpp"

#include <chrono>
#include <cstdint>
#include <deque>
#include <optional>
#include <unordered_map>
#include <variant>
#include <vector>

namespace noveltea::core {
class CompiledProject;
class SessionState;
class TypedSaveSlotStore;
} // namespace noveltea::core

namespace noveltea::runtime {

struct RuntimeCheckpointFacts {
    bool input_queue_settled = true;
    bool output_queue_settled = true;
    bool script_input_queue_settled = true;
    bool deferred_command_queue_settled = true;
    bool presentation_acknowledgements_settled = true;
    bool immediate_script_invocation_active = false;
    std::optional<core::FlowBlocker> flow_blocker;
    std::vector<std::optional<core::FlowBlocker>> detached_flow_blockers;
    core::PresentationCheckpointStatus presentation_status;
    std::optional<core::PresentationSnapshotRevision> presentation_revision;
};

struct RuntimeTransactionMutations {
    bool structural = false;
    bool time = false;
    std::chrono::milliseconds elapsed{0};
};

// Owns checkpoint readiness, candidate publication, retained checkpoints, and save requests for one
// runtime session. It receives only settled transaction facts and a coherent SessionState
// projection.
class RuntimeCheckpointService final {
public:
    RuntimeCheckpointService(const core::CompiledProject& project,
                             core::TypedSaveSlotStore& saves) noexcept;

    [[nodiscard]] const core::CheckpointGenerationState& generations() const noexcept
    {
        return m_generations;
    }
    [[nodiscard]] const core::CheckpointReadinessStatus& readiness() const noexcept
    {
        return m_readiness;
    }
    [[nodiscard]] const std::optional<core::LatestSaveCheckpoint>&
    latest_checkpoint() const noexcept
    {
        return m_latest_checkpoint;
    }
    [[nodiscard]] const std::optional<core::DeferredAutosaveRequest>&
    pending_deferred_autosave() const noexcept
    {
        return m_pending_deferred_autosave;
    }
    [[nodiscard]] core::CheckpointRuntimeObservation
    observation(const core::SessionState& session) const;
    [[nodiscard]] std::optional<core::CheckpointThumbnailCaptureRequest>
    pending_thumbnail_capture() const noexcept;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    attach_thumbnail(const core::CheckpointThumbnailCaptureRequest& request,
                     core::SaveCheckpointThumbnail thumbnail);
    [[nodiscard]] bool
    discard_thumbnail_capture(const core::CheckpointThumbnailCaptureRequest& request) noexcept;

    [[nodiscard]] core::Result<void, core::Diagnostics> record_structural_mutation();
    [[nodiscard]] core::Result<void, core::Diagnostics> record_time_mutation();
    [[nodiscard]] bool time_only_refresh_due(std::chrono::milliseconds now) const noexcept;

    // This is the sole candidate-publication path. Callers provide a const session projection;
    // this service never takes ownership of mutable runtime state or presentation backends.
    [[nodiscard]] core::Result<void, core::Diagnostics> publish_candidate(
        const core::SessionState& session,
        std::optional<core::PresentationSnapshotRevision> presentation_revision = std::nullopt);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    settle(const core::SessionState& session, const RuntimeCheckpointFacts& facts,
           RuntimeTransactionMutations mutations);
    [[nodiscard]] core::CheckpointSaveOutcome request(const core::ManualSaveRequest& request);
    [[nodiscard]] core::CheckpointSaveOutcome
    request(const core::DeferredAutosaveRequest& request) noexcept;
    [[nodiscard]] core::CheckpointSaveOutcome
    request(const core::ImmediateRetainedCheckpointWriteRequest& request);
    [[nodiscard]] std::vector<core::CheckpointSaveOutcome> take_completed_save_outcomes();
    void fail_deferred_activity_save();
    [[nodiscard]] core::Result<core::LatestSaveCheckpoint, core::Diagnostics>
    prepare_loaded_checkpoint(
        std::string encoded_save, const core::SaveState& decoded,
        std::optional<core::SaveCheckpointMetadata> stored_metadata = std::nullopt,
        std::optional<core::SaveCheckpointThumbnail> stored_thumbnail = std::nullopt,
        std::optional<core::PresentationSnapshotRevision> presentation_revision = std::nullopt);
    void commit_loaded_checkpoint(core::LatestSaveCheckpoint checkpoint) noexcept;
    void reset() noexcept;
    // Profile-backed candidates may capture a checkpoint, but must not write
    // into the active profile's save directory before host admission.
    void defer_candidate_writes() noexcept { m_candidate_writes_deferred = true; }
    void settle_candidate_writes(bool admitted);

private:
    [[nodiscard]] core::Diagnostics
    validate_reconstructibility(const RuntimeCheckpointFacts& facts) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    publish_readiness(std::vector<core::CheckpointReadinessIssue> issues);
    [[nodiscard]] core::Result<core::SaveCheckpointRevision, core::Diagnostics>
    allocate_checkpoint_revision();
    [[nodiscard]] core::CheckpointSaveOutcome
    write_checkpoint(core::TypedSaveSlotId slot, const core::LatestSaveCheckpoint& checkpoint,
                     core::CheckpointWriteSource source);
    void queue_thumbnail_capture(const core::LatestSaveCheckpoint& checkpoint) noexcept;
    void fulfill_deferred_autosave();

    const core::CompiledProject& m_project;
    core::TypedSaveSlotStore& m_saves;
    core::CheckpointGenerationState m_generations;
    core::CheckpointReadinessStatus m_readiness;
    std::optional<core::LatestSaveCheckpoint> m_latest_checkpoint;
    core::PresentationCheckpointStatus m_presentation_status{
        core::CheckpointStatusRevision::from_number(1), {}, std::nullopt};
    std::optional<core::DeferredAutosaveRequest> m_pending_deferred_autosave;
    std::optional<core::LatestSaveCheckpoint> m_deferred_autosave_target;
    std::vector<core::CheckpointSaveOutcome> m_completed_save_outcomes;
    std::unordered_map<core::TypedSaveSlotId, core::SaveCheckpointRevision,
                       core::TypedSaveSlotIdHash>
        m_written_slots;
    struct PendingThumbnailCapture {
        core::CheckpointThumbnailCaptureRequest request;
        core::LatestSaveCheckpoint checkpoint;
    };
    std::deque<PendingThumbnailCapture> m_pending_thumbnail_captures;
    std::uint64_t m_next_thumbnail_capture_token = 1;
    std::uint64_t m_next_checkpoint_revision = 1;
    std::uint64_t m_next_readiness_revision = 2;
    std::chrono::milliseconds m_next_time_only_refresh{0};
    std::chrono::milliseconds m_elapsed_runtime{0};
    bool m_candidate_writes_deferred = false;
};

} // namespace noveltea::runtime
