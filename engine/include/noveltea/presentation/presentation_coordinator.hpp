#pragma once
#ifndef NOVELTEA_PRESENTATION_PRESENTATION_COORDINATOR_HPP
#define NOVELTEA_PRESENTATION_PRESENTATION_COORDINATOR_HPP

#include "noveltea/core/checkpoint_contracts.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/runtime_messages.hpp"
#include "noveltea/presentation/runtime_presentation.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace noveltea::core {

enum class ActiveTextPresentationPhase : std::uint8_t {
    Stable,
    Reveal,
    Fade,
};

struct ActiveTextPresentationOperation {
    PresentationOperationId id;
    ActiveTextPresentationPhase phase = ActiveTextPresentationPhase::Reveal;
    LayoutClockDomain clock = LayoutClockDomain::Gameplay;
    bool operator==(const ActiveTextPresentationOperation&) const = default;
};

using CoordinatedPresentationOperation =
    std::variant<FinitePresentationOperation, AudioOperation, ActiveTextPresentationOperation>;

struct CoordinatedOperationDelivery {
    PresentationOperationMetadata metadata;
    CoordinatedPresentationOperation operation;
    bool operator==(const CoordinatedOperationDelivery&) const = default;
};

class PresentationSnapshotBackendPort {
public:
    virtual ~PresentationSnapshotBackendPort() = default;
    [[nodiscard]] virtual Result<void, Diagnostics>
    reconcile(const RuntimePresentationSnapshot& snapshot) = 0;
    virtual void reset(PresentationCancellationReason reason) = 0;
};

class PresentationOperationBackendPort {
public:
    virtual ~PresentationOperationBackendPort() = default;
    [[nodiscard]] virtual Result<void, Diagnostics>
    realize(const CoordinatedOperationDelivery& delivery) = 0;
    virtual void reset(PresentationCancellationReason reason) = 0;
};

struct BackendOperationRunning {
    auto operator<=>(const BackendOperationRunning&) const = default;
};
struct BackendOperationCompleted {
    // A deterministic fallback can settle the requested target without
    // faulting the gameplay barrier. Report its reason independently.
    std::optional<Diagnostic> advisory = std::nullopt;
    bool operator==(const BackendOperationCompleted&) const = default;
};
// Later writes took over every channel. The operation ends and releases its waits.
struct BackendOperationReplaced {
    auto operator<=>(const BackendOperationReplaced&) const = default;
};
struct BackendOperationFailed {
    PresentationFailureDomain domain;
    Diagnostic diagnostic;
    bool operator==(const BackendOperationFailed&) const = default;
};
using BackendOperationFact = std::variant<BackendOperationRunning, BackendOperationCompleted,
                                          BackendOperationReplaced, BackendOperationFailed>;

struct BackendOperationAcknowledgement {
    PresentationOperationRef operation;
    PresentationOperationSequence sequence;
    PresentationOperationOwner owner;
    BackendOperationFact fact;
    bool operator==(const BackendOperationAcknowledgement&) const = default;
};

enum class PresentationFastForwardDisposition : std::uint8_t {
    Idle,
    CompletedSkippableOperation,
    StoppedAtNonSkippableOperation,
};

struct PresentationFastForwardResult {
    PresentationFastForwardDisposition disposition = PresentationFastForwardDisposition::Idle;
    std::optional<PresentationOperationRef> operation;
};

// The one live cinematic a deliberate skip addresses, even when its policy refuses the skip.
struct CinematicSkipTarget {
    PresentationOperationId operation;
    bool skippable = false;
    bool operator==(const CinematicSkipTarget&) const = default;
};

class PresentationCoordinator {
public:
    PresentationCoordinator(PresentationSnapshotBackendPort* snapshot_backend = nullptr,
                            PresentationOperationBackendPort* operation_backend = nullptr);

    [[nodiscard]] Result<PresentationOperationLifecycle, Diagnostics>
    accept(const PresentationOperation& operation);
    [[nodiscard]] Result<PresentationOperationLifecycle, Diagnostics>
    accept(const AudioOperation& operation);
    [[nodiscard]] Result<PresentationOperationLifecycle, Diagnostics>
    accept(const ActiveTextPresentationOperation& operation);
    [[nodiscard]] Result<void, Diagnostics>
    acknowledge(const BackendOperationAcknowledgement& acknowledgement);
    [[nodiscard]] Result<void, Diagnostics> cancel(PresentationOperationRef operation,
                                                   PresentationCancellationReason reason);
    [[nodiscard]] Result<void, Diagnostics> replace(PresentationOperationRef operation,
                                                    PresentationOperationRef replacement);
    [[nodiscard]] Result<void, Diagnostics> skip(PresentationOperationRef operation);
    [[nodiscard]] Result<PresentationFastForwardResult, Diagnostics>
    fast_forward_one(bool defer_causal_audio_settlement = false);
    [[nodiscard]] std::optional<CinematicSkipTarget> cinematic_skip_target() const noexcept;
    void cancel_all(PresentationCancellationReason reason);

    [[nodiscard]] Result<void, Diagnostics>
    reconcile_snapshot(const RuntimePresentationSnapshot& snapshot);
    [[nodiscard]] Result<void, Diagnostics> deliver_pending();
    [[nodiscard]] std::optional<CoordinatedOperationDelivery>
    pending_finite_delivery(PresentationOperationId operation) const;
    void mark_delivered(PresentationOperationId operation);
    void detach_operation_completion(PresentationOperationId operation) noexcept;
    void reset_backends(PresentationCancellationReason reason);
    // Audio realizations survive a rejected session replacement; visual
    // realizations were reset and must be reconciled without replaying audio.
    void invalidate_visual_realizations() noexcept;
    // Makes a later redelivery of this live cinematic continue from its sampled playback.
    void retain_cinematic_playback(const CinematicPlaybackStatus& status);
    void clear_session();

    [[nodiscard]] const std::vector<PresentationOperationLifecycle>& lifecycles() const noexcept;
    [[nodiscard]] const PresentationCheckpointStatus& checkpoint_status() const noexcept;
    [[nodiscard]] std::optional<RuntimePresentationSnapshot> desired_snapshot() const;
    [[nodiscard]] bool has_active_visual_operation() const noexcept;
    // Whether the operation that made this Stage channel write still runs.
    [[nodiscard]] bool stage_channel_write_active(std::uint64_t serial) const noexcept;

private:
    struct Record {
        PresentationOperationLifecycle lifecycle;
        CoordinatedPresentationOperation operation;
        bool delivered = false;
        bool running_reacknowledgement_allowed = false;
    };

    [[nodiscard]] Result<PresentationOperationLifecycle, Diagnostics>
    accept_normalized(CoordinatedPresentationOperation operation,
                      PresentationOperationMetadata metadata);
    [[nodiscard]] Result<void, Diagnostics> transition_terminal(Record& record,
                                                                PresentationOperationState state);
    [[nodiscard]] Record* find(PresentationOperationRef operation);
    [[nodiscard]] const Record* find(PresentationOperationRef operation) const;
    void rebuild_views();
    void add_barrier(const PresentationOperationMetadata& metadata);
    [[nodiscard]] Result<void, Diagnostics>
    update_reconstructible_activity(const RuntimePresentationSnapshot& snapshot);

    PresentationSnapshotBackendPort* m_snapshot_backend;
    PresentationOperationBackendPort* m_operation_backend;
    std::uint64_t m_next_sequence = 1;
    std::vector<Record> m_records;
    std::vector<PresentationOperationLifecycle> m_lifecycle_view;
    PresentationCheckpointStatus m_checkpoint_status{
        CheckpointStatusRevision::from_number(1), {}, std::nullopt};
    std::optional<RuntimePresentationSnapshot> m_snapshot;
    std::optional<PresentationSnapshotRevision> m_reconciled_revision;
};

} // namespace noveltea::core

#endif // NOVELTEA_PRESENTATION_PRESENTATION_COORDINATOR_HPP
