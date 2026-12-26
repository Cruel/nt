#pragma once
#ifndef NOVELTEA_CORE_ASSET_TELEMETRY_HPP
#define NOVELTEA_CORE_ASSET_TELEMETRY_HPP

#include "noveltea/assets/asset_residency.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/loading_progress.hpp"
#include "noveltea/core/presentation_contracts.hpp"
#include "noveltea/jobs/job_types.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace noveltea::core {

class EditorAssetProfilerService;

enum class AssetTelemetryEventKind : std::uint8_t {
    AssetRequested,
    RequestCoalesced,
    PriorityPromoted,
    PriorityDemoted,
    CacheHit,
    CacheMiss,
    SourceReadStarted,
    SourceReadCompleted,
    SourceReadFailed,
    PreparationCompleted,
    PreparationFailed,
    OwnerFinalizationCompleted,
    OwnerFinalizationFailed,
    RequestFailed,
    RequestCanceled,
    PinAdded,
    PinReleased,
    Evicted,
    ReloadedAfterEviction,
    PrefetchUsed,
    PrefetchLate,
    PrefetchMiss,
    PrefetchUnused,
    BudgetPressure,
    MemoryPolicyResolved,
    CapabilityJoined,
    CapabilityEnriched,
    MandatoryCandidateStaged,
    MandatoryPublicationCommitted,
    MandatoryPublicationRolledBack,
    MandatoryPredecessorReleased,
    MandatoryPublicationStaleGenerationRejected,
    SourceGenerationAdvanced,
    Count,
};

inline constexpr std::size_t asset_telemetry_event_kind_count =
    static_cast<std::size_t>(AssetTelemetryEventKind::Count);

struct AssetTelemetryEvent {
    std::chrono::steady_clock::time_point timestamp{};
    AssetTelemetryEventKind kind = AssetTelemetryEventKind::AssetRequested;
    jobs::JobExecutionMode execution_mode = jobs::JobExecutionMode::Cooperative;
    std::optional<assets::AssetCacheKey> cache_key;
    jobs::JobId job_id;
    assets::AssetRequestId request_id;
    assets::PrefetchGenerationId prefetch_generation;
    std::optional<assets::AssetRequestReason> request_reason;
    std::optional<jobs::JobPriority> job_priority;
    assets::ResidencyCost memory;
    std::uint64_t compressed_bytes = 0;
    std::uint64_t uncompressed_bytes = 0;
    std::chrono::nanoseconds duration{};
    std::string diagnostic_code;
    std::optional<assets::ResidencyEvictionReason> eviction_reason;
    std::optional<assets::ResolvedAssetMemoryPolicy> memory_policy;
};

struct AssetTelemetryAggregates {
    std::uint64_t compressed_bytes_read = 0;
    std::uint64_t uncompressed_bytes_read = 0;
    std::chrono::nanoseconds source_read_duration{};
    std::chrono::nanoseconds preparation_duration{};
    std::chrono::nanoseconds owner_finalization_duration{};
};

struct AssetTelemetrySnapshot {
    std::array<std::uint64_t, asset_telemetry_event_kind_count> event_counts{};
    AssetTelemetryAggregates aggregates;
    assets::ResidencyAccountingSnapshot memory;
    std::vector<AssetTelemetryEvent> retained_events;
    std::uint64_t lost_event_count = 0;
    std::optional<assets::ResolvedAssetMemoryPolicy> memory_policy;
};

class AssetTelemetrySink {
public:
    virtual ~AssetTelemetrySink() = default;

    virtual void record(AssetTelemetryEvent event) noexcept = 0;
    [[nodiscard]] virtual AssetTelemetrySnapshot snapshot_on_owner() const = 0;
    virtual void
    record_accounting_change(const assets::ResidencyAccountingSnapshot& current) noexcept
    {
        (void)current;
    }
    virtual void record_inventory_maybe_changed() noexcept {}
    virtual void
    record_prefetch_generation(const struct AssetProfilerPrefetchGenerationRecord& record) noexcept
    {
        (void)record;
    }
    virtual void
    record_prefetch_generation_released(assets::PrefetchGenerationId generation) noexcept
    {
        (void)generation;
    }
    virtual void record_asset_wait_started(const struct AssetWaitStart& wait) noexcept
    {
        (void)wait;
    }
    virtual void record_asset_wait_finished(const struct AssetWaitFinish& wait) noexcept
    {
        (void)wait;
    }
};

inline constexpr std::size_t production_asset_telemetry_event_capacity = 0;
inline constexpr std::size_t editor_asset_profiler_change_capacity = 8192;

class AssetTelemetryRecorder final : public AssetTelemetrySink {
public:
    explicit AssetTelemetryRecorder(std::size_t event_capacity);
    ~AssetTelemetryRecorder() override;

    AssetTelemetryRecorder(const AssetTelemetryRecorder&) = delete;
    AssetTelemetryRecorder& operator=(const AssetTelemetryRecorder&) = delete;
    AssetTelemetryRecorder(AssetTelemetryRecorder&&) = delete;
    AssetTelemetryRecorder& operator=(AssetTelemetryRecorder&&) = delete;

    void record(AssetTelemetryEvent event) noexcept override;
    [[nodiscard]] AssetTelemetrySnapshot snapshot_on_owner() const override;
    [[nodiscard]] std::size_t event_capacity() const noexcept;

private:
    friend class EditorAssetProfilerService;

    void reset_on_owner();

    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

struct AssetProfilerSessionId {
    std::uint64_t value = 0;

    friend bool operator==(AssetProfilerSessionId, AssetProfilerSessionId) = default;
};

struct AssetProfilerSequence {
    std::uint64_t value = 0;

    friend bool operator==(AssetProfilerSequence, AssetProfilerSequence) = default;
};

struct AssetProfilerRendererEstimate {
    std::optional<std::uint64_t> ordinary_texture_bytes;
    std::optional<std::uint64_t> render_target_bytes;

    [[nodiscard]] std::optional<std::uint64_t> total_bytes() const noexcept
    {
        if (!ordinary_texture_bytes || !render_target_bytes)
            return std::nullopt;
        return *ordinary_texture_bytes + *render_target_bytes;
    }

    friend bool operator==(const AssetProfilerRendererEstimate&,
                           const AssetProfilerRendererEstimate&) = default;
};

struct AssetProfilerMemoryValues {
    assets::ResidencyCost asset;
    assets::ResidencyCost warm;
    std::uint64_t asset_ram_bytes = 0;
    AssetProfilerRendererEstimate renderer_estimate;
    std::optional<std::uint64_t> total_gpu_resource_bytes;

    friend bool operator==(const AssetProfilerMemoryValues&,
                           const AssetProfilerMemoryValues&) = default;
};

struct AssetProfilerMemoryPeaks {
    assets::ResidencyCost asset;
    std::uint64_t asset_ram_bytes = 0;
    AssetProfilerRendererEstimate renderer_estimate;
    std::optional<std::uint64_t> total_gpu_resource_bytes;

    friend bool operator==(const AssetProfilerMemoryPeaks&,
                           const AssetProfilerMemoryPeaks&) = default;
};

struct AssetProfilerStateCounts {
    std::uint64_t in_use = 0;
    std::uint64_t prefetched = 0;
    std::uint64_t cached = 0;
    std::uint64_t loading = 0;
    std::uint64_t finishing = 0;
    std::uint64_t blocked = 0;
    std::uint64_t failed = 0;

    friend bool operator==(const AssetProfilerStateCounts&,
                           const AssetProfilerStateCounts&) = default;
};

struct AssetProfilerMemorySnapshot {
    AssetProfilerMemoryValues current;
    AssetProfilerMemoryPeaks peak;
    assets::ResolvedAssetMemoryPolicy policy;
    AssetProfilerStateCounts asset_counts;
    std::uint64_t accounting_revision = 0;
    std::optional<std::uint64_t> renderer_sampled_at_ns;
};
struct AssetProfilerOutcomeTotals {
    std::uint64_t ready_before_use = 0;
    std::uint64_t loaded_too_late = 0;
    std::uint64_t not_prefetched = 0;
    std::uint64_t blocked_by_memory_limit = 0;
    std::uint64_t prefetched_but_unused = 0;
    std::uint64_t reloaded_after_removal = 0;
    std::uint64_t asset_wait_count = 0;
    std::uint64_t asset_wait_time_ns = 0;
};
enum class AssetProfilerAssetType : std::uint8_t {
    Image,
    Audio,
    Font,
    Shader,
    Material,
    Model,
};

enum class AssetProfilerState : std::uint8_t {
    Loading,
    Finishing,
    Blocked,
    InUse,
    Prefetched,
    Cached,
    Failed,
};

enum class AssetProfilerRequestOrigin : std::uint8_t {
    Startup,
    Demand,
    ExpectedNext,
    PossibleNext,
    Prefetched,
};

enum class AssetProfilerRetentionReason : std::uint8_t {
    RequiredNow,
    ExpectedNext,
    PossibleNext,
    RetainedInCache,
    Startup,
    Demand,
    Prefetched,
};

struct AssetProfilerEntry {
    assets::AssetCacheKey cache_key;
    AssetProfilerAssetType asset_type = AssetProfilerAssetType::Image;
    std::string display_identity;
    AssetProfilerState state = AssetProfilerState::Loading;
    AssetProfilerRequestOrigin request_origin = AssetProfilerRequestOrigin::Demand;
    AssetProfilerRetentionReason retention_reason = AssetProfilerRetentionReason::Demand;
    std::optional<assets::ResidencyCost> committed_cost;
    std::optional<assets::ResidencyCost> estimated_cost;
    std::uint64_t loading_memory_bytes = 0;
    std::optional<jobs::JobId> job_id;
    std::optional<assets::PrefetchGenerationId> prefetch_generation;
    bool completed_prefetch_claimed = false;
    bool removable = false;
    std::uint64_t reload_count = 0;
    core::Diagnostics diagnostics;

    friend bool operator==(const AssetProfilerEntry&, const AssetProfilerEntry&) = default;
};
struct AssetProfilerMemoryPoint {
    AssetProfilerMemoryValues values;
    AssetProfilerStateCounts asset_counts;

    friend bool operator==(const AssetProfilerMemoryPoint&,
                           const AssetProfilerMemoryPoint&) = default;
};
enum class AssetWaitResult : std::uint8_t {
    Completed,
    Failed,
    Canceled,
};

struct AssetWaitParticipant {
    assets::AssetCacheKey cache_key;
    assets::AssetRequestId request_id;
};

struct AssetWaitRecord {
    core::LoadingOperationId operation;
    core::LoadingPhase phase = core::LoadingPhase::LoadingRuntimeDemand;
    std::optional<core::PresentationSnapshotRevision> presentation_revision;
    std::uint64_t started_at_ns = 0;
    std::uint64_t duration_ns = 0;
    AssetWaitResult result = AssetWaitResult::Completed;
    std::vector<AssetWaitParticipant> waiting_requests;
    core::Diagnostics diagnostics;
};

struct AssetWaitStart {
    core::LoadingOperationId operation;
    core::LoadingPhase phase = core::LoadingPhase::LoadingRuntimeDemand;
    std::optional<core::PresentationSnapshotRevision> presentation_revision;
    std::chrono::steady_clock::time_point started_at{};
    std::vector<AssetWaitParticipant> waiting_requests;
};

struct AssetWaitFinish {
    core::LoadingOperationId operation;
    std::chrono::steady_clock::time_point finished_at{};
    AssetWaitResult result = AssetWaitResult::Completed;
    core::Diagnostics diagnostics;
};

enum class PrefetchPredictionKind : std::uint8_t {
    ExpectedNext,
    PossibleNext,
};

struct AssetProfilerPrefetchSubmissionEntry {
    assets::AssetCacheKey cache_key;
    PrefetchPredictionKind prediction = PrefetchPredictionKind::ExpectedNext;
};

struct AssetProfilerPrefetchSubmissionFailure {
    assets::AssetCacheKey cache_key;
    PrefetchPredictionKind prediction = PrefetchPredictionKind::ExpectedNext;
    core::Diagnostic diagnostic;
};

enum class AssetProfilerPredictionRoot : std::uint8_t {
    FlowExecution,
    DetachedFlowExecution,
    ProspectiveRoomEntry,
    ResidentRoomContext,
};

struct AssetProfilerPredictionProvenance {
    AssetProfilerPredictionRoot root = AssetProfilerPredictionRoot::FlowExecution;
    std::optional<std::string> room;
    std::optional<std::string> exit;
    std::optional<std::string> supplemental_hint_id;
    std::vector<std::string> reason_chain;
};

enum class AssetProfilerPredictionCostEstimateKind : std::uint8_t {
    Metadata,
    Conservative,
};

struct AssetProfilerPrefetchPlanEntry {
    assets::AssetCacheKey cache_key;
    PrefetchPredictionKind prediction = PrefetchPredictionKind::ExpectedNext;
    std::uint64_t execution_distance = 0;
    std::uint64_t execution_order = 0;
    std::uint64_t dependency_priority = 0;
    assets::ResidencyCost estimated_cost;
    AssetProfilerPredictionCostEstimateKind cost_estimate =
        AssetProfilerPredictionCostEstimateKind::Conservative;
    std::vector<AssetProfilerPredictionProvenance> provenance;
};

struct AssetProfilerOpaquePredictionFrontier {
    AssetProfilerPredictionRoot root = AssetProfilerPredictionRoot::FlowExecution;
    std::optional<std::string> room;
    std::optional<std::string> exit;
    std::optional<std::string> supplemental_hint_id;
    std::string attachment_point;
    std::vector<std::string> reason_chain;
};

enum class AssetProfilerPredictionHorizonOutcome : std::uint8_t {
    UsefulFrontierExhausted,
    WarmBudgetExhausted,
    StructuralLimitReached,
};

struct AssetProfilerPrefetchGenerationRecord {
    assets::PrefetchGenerationId generation;
    std::uint64_t timestamp_ns = 0;
    std::optional<core::PresentationSnapshotRevision> presentation_revision;
    std::uint64_t expected_next_count = 0;
    std::uint64_t possible_next_count = 0;
    AssetProfilerPredictionHorizonOutcome horizon_outcome =
        AssetProfilerPredictionHorizonOutcome::UsefulFrontierExhausted;
    std::vector<AssetProfilerPrefetchPlanEntry> prediction_plan;
    std::vector<AssetProfilerOpaquePredictionFrontier> opaque_frontiers;
    std::vector<AssetProfilerPrefetchSubmissionEntry> submitted_entries;
    std::vector<AssetProfilerPrefetchSubmissionFailure> submission_failures;
    std::uint64_t used_count = 0;
    std::uint64_t late_count = 0;
    std::uint64_t unused_count = 0;
};

struct AssetProfilerOpaquePredictionMiss {
    assets::AssetCacheKey cache_key;
    assets::AssetRequestId request_id;
    assets::PrefetchGenerationId generation;
    AssetProfilerOpaquePredictionFrontier frontier;
};
struct AssetProfilerPrefetchGenerationReleased {
    assets::PrefetchGenerationId generation;
};
struct AssetProfilerInventoryChanged {
    std::uint64_t revision = 0;
};

using AssetProfilerChangePayload =
    std::variant<AssetTelemetryEvent, AssetProfilerMemoryPoint, AssetWaitRecord,
                 AssetProfilerPrefetchGenerationRecord, AssetProfilerOpaquePredictionMiss,
                 AssetProfilerPrefetchGenerationReleased, AssetProfilerInventoryChanged>;

struct AssetProfilerChange {
    AssetProfilerSequence sequence;
    std::uint64_t timestamp_ns = 0;
    AssetProfilerChangePayload payload;
};

struct AssetProfilerSnapshot {
    AssetProfilerSessionId session_id;
    AssetProfilerSequence latest_sequence;
    std::uint64_t captured_at_ns = 0;
    AssetProfilerMemorySnapshot memory;
    AssetProfilerOutcomeTotals outcomes;
    std::vector<AssetProfilerEntry> assets;
    std::optional<AssetProfilerPrefetchGenerationRecord> active_prefetch_generation;
    std::uint64_t inventory_revision = 0;
    std::vector<AssetProfilerChange> retained_changes;
    AssetProfilerSequence earliest_retained_sequence;
    std::uint64_t lost_change_count = 0;
    bool history_complete = true;
};

struct AssetProfilerDelta {
    AssetProfilerSessionId session_id;
    AssetProfilerSequence after_sequence;
    AssetProfilerSequence latest_sequence;
    std::uint64_t captured_at_ns = 0;
    AssetProfilerMemorySnapshot memory;
    AssetProfilerOutcomeTotals outcomes;
    std::optional<std::vector<AssetProfilerEntry>> replacement_inventory;
    std::optional<AssetProfilerPrefetchGenerationRecord> active_prefetch_generation;
    std::uint64_t inventory_revision = 0;
    std::vector<AssetProfilerChange> changes;
    AssetProfilerSequence earliest_retained_sequence;
    std::uint64_t lost_change_count = 0;
    bool history_gap = false;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_ASSET_TELEMETRY_HPP
