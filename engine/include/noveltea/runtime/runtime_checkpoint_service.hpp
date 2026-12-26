#pragma once
#ifndef NOVELTEA_RUNTIME_RUNTIME_CHECKPOINT_SERVICE_HPP
#define NOVELTEA_RUNTIME_RUNTIME_CHECKPOINT_SERVICE_HPP

#include "noveltea/core/checkpoint_contracts.hpp"
#include "noveltea/core/flow.hpp"
#include "noveltea/core/result.hpp"

#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace noveltea::core {
class CompiledProject;
struct SaveState;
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
    // Gameplay has started and the consumer permits in-memory history capture.
    bool rollback_capture_enabled = false;
};

struct RuntimeTransactionMutations {
    bool structural = false;
    bool time = false;
    std::chrono::milliseconds elapsed{0};
};

struct RollbackHistoryLimits {
    std::size_t max_steps = 100;
    std::size_t memory_budget_bytes = 32u * 1024u * 1024u;
};

// Entries own structured snapshots, never encoded save strings. The cursor
// partitions a single ordered timeline into backward and forward history.
class RuntimeRollbackHistory final {
public:
    struct Entry {
        std::uint64_t id;
        std::shared_ptr<const core::SaveState> state;
        std::size_t accounted_bytes;
        std::uint64_t text_log_occurrence_id = 0;
    };

    explicit RuntimeRollbackHistory(RollbackHistoryLimits limits = {}) noexcept : m_limits(limits)
    {
    }
    [[nodiscard]] bool capture(core::SaveState state, std::size_t accounted_bytes,
                               std::uint64_t text_log_occurrence_id = 0);
    [[nodiscard]] std::size_t backward_depth() const noexcept;
    [[nodiscard]] std::size_t forward_depth() const noexcept;
    [[nodiscard]] std::size_t retained_bytes() const noexcept { return m_retained_bytes; }
    [[nodiscard]] const Entry* backward_target(std::size_t steps) const noexcept;
    [[nodiscard]] const Entry* forward_target(std::size_t steps) const noexcept;
    [[nodiscard]] const Entry* find(std::uint64_t id) const noexcept;
    [[nodiscard]] const Entry* text_log_target(std::uint64_t occurrence_id) const noexcept;
    // Prepare a candidate-local timeline. The source remains unchanged until
    // the caller admits the entire restored session.
    [[nodiscard]] std::optional<RuntimeRollbackHistory> fork_at(std::uint64_t id) const;
    void diverge() noexcept;
    void depart() noexcept;
    void clear() noexcept;

private:
    RollbackHistoryLimits m_limits;
    std::deque<Entry> m_entries;
    std::size_t m_cursor = 0;
    std::size_t m_retained_bytes = 0;
    std::uint64_t m_next_id = 1;
    bool m_at_entry = false;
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
    [[nodiscard]] const RuntimeRollbackHistory& rollback_history() const noexcept
    {
        return m_rollback_history;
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
        std::optional<core::PresentationSnapshotRevision> presentation_revision = std::nullopt,
        std::optional<core::SaveState>* rollback_projection = nullptr);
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
    void adopt_rollback_history(RuntimeRollbackHistory history, const core::SessionState& session);
    void diverge_rollback() noexcept { m_rollback_history.depart(); }
    void block_rollback() noexcept
    {
        m_rollback_history.clear();
        m_last_rollback_boundary.reset();
    }
    [[nodiscard]] core::Diagnostics take_rollback_diagnostics()
    {
        return std::exchange(m_rollback_diagnostics, {});
    }

private:
    struct RollbackBoundary {
        enum class Kind : std::uint8_t {
            Room,
            Input,
            ActivityPreEntry
        };
        Kind kind;
        std::uint64_t owner;
        std::uint64_t occurrence;
        std::optional<core::SceneStepId> step;
        bool operator==(const RollbackBoundary&) const = default;
    };
    [[nodiscard]] std::optional<RollbackBoundary>
    rollback_boundary(const core::SessionState& session) const;
    void capture_rollback(const core::SessionState& session,
                          std::optional<core::SaveState> projection);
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
    std::uint64_t m_next_checkpoint_revision = 1;
    std::uint64_t m_next_readiness_revision = 2;
    std::chrono::milliseconds m_next_time_only_refresh{0};
    std::chrono::milliseconds m_elapsed_runtime{0};
    bool m_candidate_writes_deferred = false;
    RuntimeRollbackHistory m_rollback_history;
    std::optional<RollbackBoundary> m_last_rollback_boundary;
    std::optional<std::uint64_t> m_rollback_room_sequence;
    bool m_rollback_activity_active = false;
    std::uint64_t m_last_log_occurrence = 0;
    bool m_seed_loaded_rollback = false;
    core::Diagnostics m_rollback_diagnostics;
};

} // namespace noveltea::runtime

#endif // NOVELTEA_RUNTIME_RUNTIME_CHECKPOINT_SERVICE_HPP
