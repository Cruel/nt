#include "core/editor_asset_profiler_service.hpp"

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/jobs/owner_thread.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace noveltea::core {
namespace {

std::atomic<std::uint64_t> next_session_id{1};

AssetProfilerSessionId allocate_session_id() noexcept
{
    const auto value = next_session_id.fetch_add(1, std::memory_order_relaxed);
    if (value == 0)
        std::abort();
    return AssetProfilerSessionId{value};
}

bool retain_in_profiler_history(const AssetTelemetryEvent& event) noexcept
{
    switch (event.kind) {
    case AssetTelemetryEventKind::SourceReadCompleted:
    case AssetTelemetryEventKind::SourceReadFailed:
    case AssetTelemetryEventKind::PreparationCompleted:
    case AssetTelemetryEventKind::PreparationFailed:
    case AssetTelemetryEventKind::OwnerFinalizationCompleted:
    case AssetTelemetryEventKind::OwnerFinalizationFailed:
    case AssetTelemetryEventKind::RequestFailed:
    case AssetTelemetryEventKind::Evicted:
    case AssetTelemetryEventKind::ReloadedAfterEviction:
    case AssetTelemetryEventKind::PrefetchUsed:
    case AssetTelemetryEventKind::PrefetchLate:
    case AssetTelemetryEventKind::PrefetchMiss:
    case AssetTelemetryEventKind::PrefetchUnused:
    case AssetTelemetryEventKind::MemoryPolicyResolved:
    case AssetTelemetryEventKind::CapabilityJoined:
    case AssetTelemetryEventKind::CapabilityEnriched:
    case AssetTelemetryEventKind::MandatoryCandidateStaged:
    case AssetTelemetryEventKind::MandatoryPublicationCommitted:
    case AssetTelemetryEventKind::MandatoryPublicationRolledBack:
    case AssetTelemetryEventKind::MandatoryPredecessorReleased:
    case AssetTelemetryEventKind::MandatoryPublicationStaleGenerationRejected:
    case AssetTelemetryEventKind::SourceGenerationAdvanced:
        return true;
    case AssetTelemetryEventKind::BudgetPressure:
        return event.prefetch_generation.valid() &&
               (event.diagnostic_code == "assets.prefetch_plan_warm_budget" ||
                event.diagnostic_code == "assets.prefetch_allowance_exceeded" ||
                event.diagnostic_code == "assets.prefetch_preparation_rejected" ||
                event.diagnostic_code == "assets.prefetch_preparation_resize_rejected" ||
                event.diagnostic_code == "assets.prefetch_residency_rejected" ||
                event.diagnostic_code == "assets.prefetch_enrichment_rejected");
    default:
        return false;
    }
}

bool is_prefetch_memory_rejection(std::string_view code) noexcept
{
    return code == "assets.prefetch_plan_warm_budget" ||
           code == "assets.prefetch_allowance_exceeded" ||
           code == "assets.prefetch_preparation_rejected" ||
           code == "assets.prefetch_preparation_resize_rejected" ||
           code == "assets.prefetch_residency_rejected" ||
           code == "assets.prefetch_enrichment_rejected";
}

std::uint64_t elapsed_ns(std::chrono::steady_clock::time_point start,
                         std::chrono::steady_clock::time_point now) noexcept
{
    const auto elapsed = now - start;
    return static_cast<std::uint64_t>(std::max<std::int64_t>(
        0, std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count()));
}

std::uint64_t asset_ram_bytes(const assets::ResidencyCost& cost) noexcept
{
    return cost.source_bytes + cost.prepared_cpu_bytes + cost.audio_bytes;
}

void update_memory_peak(AssetProfilerMemoryPeaks& peak,
                        const AssetProfilerMemoryValues& current) noexcept
{
    peak.asset.source_bytes = std::max(peak.asset.source_bytes, current.asset.source_bytes);
    peak.asset.prepared_cpu_bytes =
        std::max(peak.asset.prepared_cpu_bytes, current.asset.prepared_cpu_bytes);
    peak.asset.gpu_bytes = std::max(peak.asset.gpu_bytes, current.asset.gpu_bytes);
    peak.asset.audio_bytes = std::max(peak.asset.audio_bytes, current.asset.audio_bytes);
    peak.asset.temporary_bytes =
        std::max(peak.asset.temporary_bytes, current.asset.temporary_bytes);
    peak.asset_ram_bytes = std::max(peak.asset_ram_bytes, current.asset_ram_bytes);
    if (current.renderer_estimate.ordinary_texture_bytes) {
        peak.renderer_estimate.ordinary_texture_bytes =
            std::max(peak.renderer_estimate.ordinary_texture_bytes.value_or(0),
                     *current.renderer_estimate.ordinary_texture_bytes);
    }
    if (current.renderer_estimate.render_target_bytes) {
        peak.renderer_estimate.render_target_bytes =
            std::max(peak.renderer_estimate.render_target_bytes.value_or(0),
                     *current.renderer_estimate.render_target_bytes);
    }
    if (current.total_gpu_resource_bytes) {
        peak.total_gpu_resource_bytes =
            std::max(peak.total_gpu_resource_bytes.value_or(0), *current.total_gpu_resource_bytes);
    }
}

AssetProfilerStateCounts state_counts(const std::vector<AssetProfilerEntry>& inventory) noexcept
{
    AssetProfilerStateCounts counts;
    for (const auto& entry : inventory) {
        switch (entry.state) {
        case AssetProfilerState::InUse:
            ++counts.in_use;
            break;
        case AssetProfilerState::Prefetched:
            ++counts.prefetched;
            break;
        case AssetProfilerState::Cached:
            ++counts.cached;
            break;
        case AssetProfilerState::Loading:
            ++counts.loading;
            break;
        case AssetProfilerState::Finishing:
            ++counts.finishing;
            break;
        case AssetProfilerState::Blocked:
            ++counts.blocked;
            break;
        case AssetProfilerState::Failed:
            ++counts.failed;
            break;
        }
    }
    return counts;
}

// Large plans can contain hundreds of candidates with many repeated provenance strings.
// Bound the variable-size part of history independently of the ordinary event count.
constexpr std::size_t prediction_history_budget = 4 * 1024 * 1024;

template<typename Provenance> std::size_t provenance_weight(const Provenance& value) noexcept
{
    std::size_t bytes = 128;
    for (const auto* field : {&value.room, &value.exit, &value.supplemental_hint_id})
        if (*field)
            bytes += (*field)->size();
    for (const auto& reason : value.reason_chain)
        bytes += 32 + reason.size();
    return bytes;
}

std::size_t diagnostic_weight(const Diagnostic& value) noexcept
{
    std::size_t bytes = 128 + value.code.size() + value.message.size() + value.source_path.size() +
                        value.json_pointer.size();
    for (const auto& cause : value.causes)
        bytes += diagnostic_weight(cause);
    return bytes;
}

std::size_t prediction_history_weight(const AssetProfilerChangePayload& payload) noexcept
{
    const auto* record = std::get_if<AssetProfilerPrefetchGenerationRecord>(&payload);
    if (!record)
        return 0;
    std::size_t bytes = 0;
    for (const auto& entry : record->prediction_plan) {
        bytes += 256 + entry.cache_key.stable_identity.size();
        for (const auto& provenance : entry.provenance)
            bytes += provenance_weight(provenance);
    }
    for (const auto& frontier : record->opaque_frontiers)
        bytes += provenance_weight(frontier) + frontier.attachment_point.size();
    for (const auto& entry : record->submitted_entries)
        bytes += 128 + entry.cache_key.stable_identity.size();
    for (const auto& failure : record->submission_failures)
        bytes +=
            128 + failure.cache_key.stable_identity.size() + diagnostic_weight(failure.diagnostic);
    return bytes;
}

constexpr auto renderer_sample_interval = std::chrono::seconds(1);

} // namespace

struct EditorAssetProfilerService::Impl {
    explicit Impl(ClockNow clock)
        : recorder(production_asset_telemetry_event_capacity),
          clock_now(clock ? std::move(clock)
                          : ClockNow{[] { return std::chrono::steady_clock::now(); }})
    {
        reset_session_unlocked();
    }

    void reset_session_unlocked()
    {
        session_id = allocate_session_id();
        session_started = clock_now();
        next_sequence = 1;
        change_start = 0;
        retained_change_count = 0;
        lost_change_count = 0;
        prediction_history_bytes = 0;
        inventory.clear();
        inventory_revision = 0;
        inventory_dirty = true;
        accounting_revision = 0;
        flushed_accounting_revision = 0;
        flushed_inventory_revision = 0;
        memory_current = {};
        memory_peak = {};
        current_state_counts = {};
        renderer_sampled_at.reset();
        renderer_sampled_at_ns.reset();
        renderer_history_dirty = false;
        last_memory_point.reset();
        outcomes = {};
        prefetch_generations.clear();
        active_prefetch_generation.reset();
        active_predictions.clear();
        active_waits.clear();
        changes.clear();
        changes.resize(editor_asset_profiler_change_capacity);
    }

    AssetProfilerSequence allocate_sequence_unlocked() noexcept
    {
        if (next_sequence == 0)
            std::abort();
        return AssetProfilerSequence{next_sequence++};
    }

    void append_change_unlocked(AssetProfilerChangePayload payload)
    {
        AssetProfilerChange change{.sequence = allocate_sequence_unlocked(),
                                   .timestamp_ns = elapsed_ns(session_started, clock_now()),
                                   .payload = std::move(payload)};
        const auto weight = prediction_history_weight(change.payload);
        // Preserve a contiguous suffix so existing cursor-gap recovery remains correct.
        // A single unusually large plan is retained rather than dropping the latest detail.
        while (retained_change_count != 0 &&
               (retained_change_count == changes.size() ||
                (weight != 0 && prediction_history_bytes + weight > prediction_history_budget))) {
            prediction_history_bytes -= prediction_history_weight(changes[change_start].payload);
            changes[change_start] = {};
            change_start = (change_start + 1) % changes.size();
            --retained_change_count;
            ++lost_change_count;
        }
        const auto index = (change_start + retained_change_count) % changes.size();
        changes[index] = std::move(change);
        prediction_history_bytes += weight;
        ++retained_change_count;
    }

    void enforce_generation_capacity_unlocked()
    {
        while (prefetch_generations.size() > editor_asset_profiler_change_capacity) {
            auto oldest = prefetch_generations.end();
            for (auto candidate = prefetch_generations.begin();
                 candidate != prefetch_generations.end(); ++candidate) {
                if (active_prefetch_generation &&
                    candidate->first == active_prefetch_generation->value) {
                    continue;
                }
                if (oldest == prefetch_generations.end() || candidate->first < oldest->first)
                    oldest = candidate;
            }
            if (oldest == prefetch_generations.end())
                break;
            prefetch_generations.erase(oldest);
        }
    }

    void prune_unreferenced_generations_unlocked()
    {
        std::unordered_set<std::uint64_t> retained;
        if (active_prefetch_generation)
            retained.insert(active_prefetch_generation->value);
        for (const auto& entry : inventory) {
            if (entry.prefetch_generation)
                retained.insert(entry.prefetch_generation->value);
        }
        std::erase_if(prefetch_generations,
                      [&](const auto& item) { return !retained.contains(item.first); });
    }

    jobs::OwnerThreadGuard owner_thread;
    AssetTelemetryRecorder recorder;
    ClockNow clock_now;
    mutable std::mutex mutex;
    AssetProfilerSessionId session_id;
    std::chrono::steady_clock::time_point session_started{};
    std::uint64_t next_sequence = 1;
    std::vector<AssetProfilerChange> changes;
    std::size_t change_start = 0;
    std::size_t retained_change_count = 0;
    std::size_t prediction_history_bytes = 0;
    std::uint64_t lost_change_count = 0;
    std::function<std::vector<AssetProfilerEntry>()> inventory_provider;
    std::function<std::pair<assets::ResidencyAccountingSnapshot, assets::ResidencyCost>()>
        memory_provider;
    std::function<AssetProfilerRendererEstimate()> renderer_provider;
    assets::ResolvedAssetMemoryPolicy policy;
    AssetProfilerMemoryValues memory_current;
    AssetProfilerMemoryPeaks memory_peak;
    AssetProfilerStateCounts current_state_counts;
    std::uint64_t accounting_revision = 0;
    std::uint64_t flushed_accounting_revision = 0;
    std::uint64_t flushed_inventory_revision = 0;
    std::optional<std::chrono::steady_clock::time_point> renderer_sampled_at;
    std::optional<std::uint64_t> renderer_sampled_at_ns;
    bool renderer_history_dirty = false;
    std::optional<AssetProfilerMemoryPoint> last_memory_point;
    std::vector<AssetProfilerEntry> inventory;
    std::uint64_t inventory_revision = 0;
    bool inventory_dirty = true;
    AssetProfilerOutcomeTotals outcomes;
    std::unordered_map<std::uint64_t, AssetProfilerPrefetchGenerationRecord> prefetch_generations;
    std::optional<assets::PrefetchGenerationId> active_prefetch_generation;
    std::vector<std::pair<assets::AssetCacheKey, PrefetchPredictionKind>> active_predictions;
    struct ActiveWait {
        LoadingPhase phase = LoadingPhase::LoadingRuntimeDemand;
        std::optional<PresentationSnapshotRevision> presentation_revision;
        std::chrono::steady_clock::time_point started_at{};
        std::vector<AssetWaitParticipant> waiting_requests;
    };
    std::unordered_map<std::uint64_t, ActiveWait> active_waits;
};

EditorAssetProfilerService::EditorAssetProfilerService(ClockNow clock_now)
    : m_impl(std::make_unique<Impl>(std::move(clock_now)))
{
}

EditorAssetProfilerService::~EditorAssetProfilerService() = default;

void EditorAssetProfilerService::record(AssetTelemetryEvent event) noexcept
{
    std::lock_guard lock(m_impl->mutex);
    m_impl->recorder.record(event);
    if (event.cache_key.has_value())
        m_impl->inventory_dirty = true;
    if (event.kind == AssetTelemetryEventKind::MemoryPolicyResolved && event.memory_policy) {
        m_impl->policy = *event.memory_policy;
        m_impl->memory_current.asset = event.memory;
        m_impl->memory_current.asset_ram_bytes = asset_ram_bytes(event.memory);
        m_impl->memory_peak = {};
        update_memory_peak(m_impl->memory_peak, m_impl->memory_current);
        ++m_impl->accounting_revision;
        m_impl->inventory_dirty = true;
    }
    const bool demand_outcome = event.request_reason != assets::AssetRequestReason::Startup;
    switch (event.kind) {
    case AssetTelemetryEventKind::PrefetchUsed:
        if (demand_outcome)
            ++m_impl->outcomes.ready_before_use;
        break;
    case AssetTelemetryEventKind::PrefetchLate:
        if (demand_outcome)
            ++m_impl->outcomes.loaded_too_late;
        break;
    case AssetTelemetryEventKind::PrefetchMiss:
        if (demand_outcome)
            ++m_impl->outcomes.not_prefetched;
        break;
    case AssetTelemetryEventKind::PrefetchUnused:
        ++m_impl->outcomes.prefetched_but_unused;
        break;
    case AssetTelemetryEventKind::ReloadedAfterEviction:
        ++m_impl->outcomes.reloaded_after_removal;
        break;
    case AssetTelemetryEventKind::BudgetPressure:
        if (event.prefetch_generation.valid() &&
            is_prefetch_memory_rejection(event.diagnostic_code))
            ++m_impl->outcomes.blocked_by_memory_limit;
        break;
    default:
        break;
    }

    if (event.prefetch_generation.valid()) {
        auto found = m_impl->prefetch_generations.find(event.prefetch_generation.value);
        if (found != m_impl->prefetch_generations.end()) {
            if (event.kind == AssetTelemetryEventKind::PrefetchUsed && demand_outcome)
                ++found->second.used_count;
            else if (event.kind == AssetTelemetryEventKind::PrefetchLate && demand_outcome)
                ++found->second.late_count;
            else if (event.kind == AssetTelemetryEventKind::PrefetchUnused)
                ++found->second.unused_count;
            else
                found = m_impl->prefetch_generations.end();
            if (found != m_impl->prefetch_generations.end())
                m_impl->append_change_unlocked(found->second);
        }
    }

    std::optional<AssetProfilerOpaquePredictionMiss> opaque_prediction_miss;
    if (event.kind == AssetTelemetryEventKind::PrefetchMiss && demand_outcome && event.cache_key &&
        m_impl->active_prefetch_generation) {
        const auto generation =
            m_impl->prefetch_generations.find(m_impl->active_prefetch_generation->value);
        if (generation != m_impl->prefetch_generations.end()) {
            const bool was_planned =
                std::ranges::any_of(generation->second.prediction_plan, [&](const auto& entry) {
                    return entry.cache_key == *event.cache_key;
                });
            const AssetProfilerOpaquePredictionFrontier* unique_frontier = nullptr;
            bool ambiguous_frontier = false;
            for (const auto& frontier : generation->second.opaque_frontiers) {
                if (frontier.attachment_point.empty())
                    continue;
                if (unique_frontier == nullptr) {
                    unique_frontier = &frontier;
                    continue;
                }
                if (frontier.attachment_point != unique_frontier->attachment_point) {
                    ambiguous_frontier = true;
                    break;
                }
            }
            if (!was_planned && unique_frontier != nullptr && !ambiguous_frontier) {
                opaque_prediction_miss = AssetProfilerOpaquePredictionMiss{
                    .cache_key = *event.cache_key,
                    .request_id = event.request_id,
                    .generation = generation->second.generation,
                    .frontier = *unique_frontier,
                };
            }
        }
    }

    if (!retain_in_profiler_history(event)) {
        if (opaque_prediction_miss)
            m_impl->append_change_unlocked(std::move(*opaque_prediction_miss));
        return;
    }

    event.timestamp = m_impl->clock_now();
    m_impl->append_change_unlocked(std::move(event));
    if (opaque_prediction_miss)
        m_impl->append_change_unlocked(std::move(*opaque_prediction_miss));
}

void EditorAssetProfilerService::record_prefetch_generation(
    const AssetProfilerPrefetchGenerationRecord& source_record) noexcept
{
    std::lock_guard lock(m_impl->mutex);
    auto record = source_record;
    record.timestamp_ns = elapsed_ns(m_impl->session_started, m_impl->clock_now());
    m_impl->active_prefetch_generation = record.generation;
    m_impl->active_predictions.clear();
    for (const auto& entry : record.submitted_entries)
        m_impl->active_predictions.emplace_back(entry.cache_key, entry.prediction);
    auto existing = m_impl->prefetch_generations.find(record.generation.value);
    if (existing == m_impl->prefetch_generations.end()) {
        for (const auto& failure : record.submission_failures) {
            if (is_prefetch_memory_rejection(failure.diagnostic.code))
                ++m_impl->outcomes.blocked_by_memory_limit;
        }
        m_impl->prefetch_generations.emplace(record.generation.value, record);
    } else {
        existing->second = record;
    }
    m_impl->enforce_generation_capacity_unlocked();
    m_impl->append_change_unlocked(std::move(record));
    m_impl->inventory_dirty = true;
}

void EditorAssetProfilerService::record_prefetch_generation_released(
    assets::PrefetchGenerationId generation) noexcept
{
    std::lock_guard lock(m_impl->mutex);
    if (m_impl->active_prefetch_generation != generation)
        return;
    m_impl->active_prefetch_generation.reset();
    m_impl->active_predictions.clear();
    m_impl->append_change_unlocked(AssetProfilerPrefetchGenerationReleased{generation});
    m_impl->inventory_dirty = true;
}

void EditorAssetProfilerService::record_asset_wait_started(const AssetWaitStart& wait) noexcept
{
    if (!wait.operation.valid() || wait.waiting_requests.empty())
        return;
    std::lock_guard lock(m_impl->mutex);
    m_impl->active_waits.try_emplace(
        wait.operation.value, Impl::ActiveWait{.phase = wait.phase,
                                               .presentation_revision = wait.presentation_revision,
                                               .started_at = wait.started_at,
                                               .waiting_requests = wait.waiting_requests});
}

void EditorAssetProfilerService::record_asset_wait_finished(const AssetWaitFinish& wait) noexcept
{
    if (!wait.operation.valid())
        return;
    std::lock_guard lock(m_impl->mutex);
    const auto active = m_impl->active_waits.find(wait.operation.value);
    if (active == m_impl->active_waits.end())
        return;
    AssetWaitRecord record{
        .operation = wait.operation,
        .phase = active->second.phase,
        .presentation_revision = active->second.presentation_revision,
        .started_at_ns = elapsed_ns(m_impl->session_started, active->second.started_at),
        .duration_ns = elapsed_ns(active->second.started_at, wait.finished_at),
        .result = wait.result,
        .waiting_requests = std::move(active->second.waiting_requests),
        .diagnostics = wait.diagnostics,
    };
    m_impl->active_waits.erase(active);
    if (record.result != AssetWaitResult::Canceled) {
        ++m_impl->outcomes.asset_wait_count;
        m_impl->outcomes.asset_wait_time_ns += record.duration_ns;
    }
    m_impl->append_change_unlocked(std::move(record));
}

void EditorAssetProfilerService::record_accounting_change(
    const assets::ResidencyAccountingSnapshot& current) noexcept
{
    std::lock_guard lock(m_impl->mutex);
    m_impl->memory_current.asset = current.current;
    m_impl->memory_current.asset_ram_bytes = asset_ram_bytes(current.current);
    update_memory_peak(m_impl->memory_peak, m_impl->memory_current);
    ++m_impl->accounting_revision;
    m_impl->inventory_dirty = true;
}

void EditorAssetProfilerService::record_inventory_maybe_changed() noexcept
{
    std::lock_guard lock(m_impl->mutex);
    m_impl->inventory_dirty = true;
}

AssetTelemetrySnapshot EditorAssetProfilerService::snapshot_on_owner() const
{
    std::lock_guard lock(m_impl->mutex);
    return m_impl->recorder.snapshot_on_owner();
}

AssetProfilerSnapshot EditorAssetProfilerService::capture_on_owner() const
{
    refresh_inventory_on_owner();
    refresh_memory_on_owner();
    (void)sample_renderer_on_owner(false);
    std::lock_guard lock(m_impl->mutex);
    AssetProfilerSnapshot snapshot;
    snapshot.session_id = m_impl->session_id;
    snapshot.latest_sequence = AssetProfilerSequence{m_impl->next_sequence - 1};
    snapshot.captured_at_ns = elapsed_ns(m_impl->session_started, m_impl->clock_now());
    snapshot.lost_change_count = m_impl->lost_change_count;
    snapshot.history_complete = m_impl->lost_change_count == 0;
    snapshot.assets = m_impl->inventory;
    if (m_impl->active_prefetch_generation) {
        const auto active =
            m_impl->prefetch_generations.find(m_impl->active_prefetch_generation->value);
        if (active != m_impl->prefetch_generations.end())
            snapshot.active_prefetch_generation = active->second;
    }
    snapshot.inventory_revision = m_impl->inventory_revision;
    snapshot.outcomes = m_impl->outcomes;
    snapshot.memory = {.current = m_impl->memory_current,
                       .peak = m_impl->memory_peak,
                       .policy = m_impl->policy,
                       .asset_counts = m_impl->current_state_counts,
                       .accounting_revision = m_impl->accounting_revision,
                       .renderer_sampled_at_ns = m_impl->renderer_sampled_at_ns};
    snapshot.retained_changes.reserve(m_impl->retained_change_count);
    for (std::size_t offset = 0; offset < m_impl->retained_change_count; ++offset) {
        const auto index = (m_impl->change_start + offset) % m_impl->changes.size();
        snapshot.retained_changes.push_back(m_impl->changes[index]);
    }
    if (!snapshot.retained_changes.empty())
        snapshot.earliest_retained_sequence = snapshot.retained_changes.front().sequence;
    return snapshot;
}

void EditorAssetProfilerService::refresh_inventory_on_owner() const
{
    m_impl->owner_thread.assert_owner_thread();
    std::function<std::vector<AssetProfilerEntry>()> provider;
    {
        std::lock_guard lock(m_impl->mutex);
        if (m_impl->inventory_dirty && m_impl->inventory_provider) {
            provider = m_impl->inventory_provider;
            m_impl->inventory_dirty = false;
        }
    }
    if (!provider)
        return;

    auto inventory = provider();
    std::lock_guard lock(m_impl->mutex);
    for (auto& entry : inventory) {
        const auto prediction =
            std::find_if(m_impl->active_predictions.begin(), m_impl->active_predictions.end(),
                         [&](const auto& current) { return current.first == entry.cache_key; });
        if (prediction == m_impl->active_predictions.end() ||
            entry.state != AssetProfilerState::Prefetched)
            continue;
        if (prediction->second == PrefetchPredictionKind::ExpectedNext) {
            entry.request_origin = AssetProfilerRequestOrigin::ExpectedNext;
            entry.retention_reason = AssetProfilerRetentionReason::ExpectedNext;
        } else {
            entry.request_origin = AssetProfilerRequestOrigin::PossibleNext;
            entry.retention_reason = AssetProfilerRetentionReason::PossibleNext;
        }
    }
    if (inventory != m_impl->inventory) {
        m_impl->inventory = std::move(inventory);
        m_impl->current_state_counts = state_counts(m_impl->inventory);
        ++m_impl->inventory_revision;
        m_impl->append_change_unlocked(AssetProfilerInventoryChanged{m_impl->inventory_revision});
    }
    m_impl->prune_unreferenced_generations_unlocked();
}

void EditorAssetProfilerService::refresh_memory_on_owner() const
{
    m_impl->owner_thread.assert_owner_thread();
    std::function<std::pair<assets::ResidencyAccountingSnapshot, assets::ResidencyCost>()> provider;
    {
        std::lock_guard lock(m_impl->mutex);
        provider = m_impl->memory_provider;
    }
    if (!provider)
        return;

    auto [accounting, warm] = provider();
    std::lock_guard lock(m_impl->mutex);
    m_impl->memory_current.asset = accounting.current;
    m_impl->memory_current.warm = warm;
    m_impl->memory_current.asset_ram_bytes = asset_ram_bytes(accounting.current);
    update_memory_peak(m_impl->memory_peak, m_impl->memory_current);
}

bool EditorAssetProfilerService::sample_renderer_on_owner(bool force) const
{
    m_impl->owner_thread.assert_owner_thread();
    std::function<AssetProfilerRendererEstimate()> provider;
    std::chrono::steady_clock::time_point sampled_at;
    {
        std::lock_guard lock(m_impl->mutex);
        provider = m_impl->renderer_provider;
        if (!provider)
            return false;
        sampled_at = m_impl->clock_now();
        if (!force && m_impl->renderer_sampled_at &&
            sampled_at - *m_impl->renderer_sampled_at < renderer_sample_interval) {
            return false;
        }
    }

    const auto estimate = provider();
    std::lock_guard lock(m_impl->mutex);
    const auto previous_estimate = m_impl->memory_current.renderer_estimate;
    const auto previous_total = m_impl->memory_current.total_gpu_resource_bytes;
    m_impl->memory_current.renderer_estimate = estimate;
    m_impl->memory_current.total_gpu_resource_bytes = estimate.total_bytes();
    m_impl->renderer_sampled_at = sampled_at;
    m_impl->renderer_sampled_at_ns = elapsed_ns(m_impl->session_started, sampled_at);
    update_memory_peak(m_impl->memory_peak, m_impl->memory_current);
    const bool changed = previous_estimate != estimate ||
                         previous_total != m_impl->memory_current.total_gpu_resource_bytes;
    m_impl->renderer_history_dirty = m_impl->renderer_history_dirty || changed;
    return changed;
}

void EditorAssetProfilerService::flush_frame_on_owner() const
{
    m_impl->owner_thread.assert_owner_thread();
    refresh_inventory_on_owner();
    refresh_memory_on_owner();
    (void)sample_renderer_on_owner(false);

    std::lock_guard lock(m_impl->mutex);
    const AssetProfilerMemoryPoint point{.values = m_impl->memory_current,
                                         .asset_counts = m_impl->current_state_counts};
    const bool state_changed = m_impl->accounting_revision != m_impl->flushed_accounting_revision ||
                               m_impl->inventory_revision != m_impl->flushed_inventory_revision ||
                               m_impl->renderer_history_dirty;
    if (state_changed && (!m_impl->last_memory_point || *m_impl->last_memory_point != point)) {
        m_impl->append_change_unlocked(point);
        m_impl->last_memory_point = point;
    }
    m_impl->flushed_accounting_revision = m_impl->accounting_revision;
    m_impl->flushed_inventory_revision = m_impl->inventory_revision;
    m_impl->renderer_history_dirty = false;
}

core::Result<AssetProfilerDelta, core::Diagnostic>
EditorAssetProfilerService::capture_delta_on_owner(AssetProfilerSessionId expected_session,
                                                   AssetProfilerSequence after_sequence) const
{
    refresh_inventory_on_owner();
    refresh_memory_on_owner();
    (void)sample_renderer_on_owner(false);
    std::lock_guard lock(m_impl->mutex);
    if (expected_session != m_impl->session_id) {
        return core::Result<AssetProfilerDelta, core::Diagnostic>::failure(
            {.code = "assets.editor_profiler_session_mismatch",
             .message = "Asset profiler session changed; request a full snapshot"});
    }
    const AssetProfilerSequence latest{m_impl->next_sequence - 1};
    if (after_sequence.value > latest.value) {
        return core::Result<AssetProfilerDelta, core::Diagnostic>::failure(
            {.code = "assets.editor_profiler_cursor_invalid",
             .message = "Asset profiler cursor is newer than the active session"});
    }

    AssetProfilerDelta delta;
    delta.session_id = m_impl->session_id;
    delta.after_sequence = after_sequence;
    delta.latest_sequence = latest;
    delta.captured_at_ns = elapsed_ns(m_impl->session_started, m_impl->clock_now());
    delta.lost_change_count = m_impl->lost_change_count;
    delta.inventory_revision = m_impl->inventory_revision;
    delta.outcomes = m_impl->outcomes;
    if (m_impl->active_prefetch_generation) {
        const auto active =
            m_impl->prefetch_generations.find(m_impl->active_prefetch_generation->value);
        if (active != m_impl->prefetch_generations.end())
            delta.active_prefetch_generation = active->second;
    }
    delta.memory = {.current = m_impl->memory_current,
                    .peak = m_impl->memory_peak,
                    .policy = m_impl->policy,
                    .asset_counts = m_impl->current_state_counts,
                    .accounting_revision = m_impl->accounting_revision,
                    .renderer_sampled_at_ns = m_impl->renderer_sampled_at_ns};
    if (m_impl->retained_change_count != 0) {
        const auto earliest = m_impl->changes[m_impl->change_start].sequence;
        delta.earliest_retained_sequence = earliest;
        delta.history_gap =
            m_impl->lost_change_count != 0 && after_sequence.value < earliest.value - 1;
        if (delta.history_gap)
            delta.replacement_inventory.emplace();
        for (std::size_t offset = 0; offset < m_impl->retained_change_count; ++offset) {
            const auto index = (m_impl->change_start + offset) % m_impl->changes.size();
            const auto& change = m_impl->changes[index];
            if (change.sequence.value > after_sequence.value &&
                std::holds_alternative<AssetProfilerInventoryChanged>(change.payload)) {
                delta.replacement_inventory = m_impl->inventory;
            }
            if (delta.history_gap || change.sequence.value > after_sequence.value)
                delta.changes.push_back(change);
        }
    }
    if (delta.history_gap)
        delta.replacement_inventory = m_impl->inventory;
    return core::Result<AssetProfilerDelta, core::Diagnostic>::success(std::move(delta));
}

void EditorAssetProfilerService::rotate_session_on_owner()
{
    m_impl->owner_thread.assert_owner_thread();
    {
        std::lock_guard lock(m_impl->mutex);
        m_impl->recorder.reset_on_owner();
        m_impl->reset_session_unlocked();
    }
    refresh_inventory_on_owner();
    refresh_memory_on_owner();
    (void)sample_renderer_on_owner(true);
}

AssetProfilerSessionId EditorAssetProfilerService::session_id_on_owner() const
{
    m_impl->owner_thread.assert_owner_thread();
    std::lock_guard lock(m_impl->mutex);
    return m_impl->session_id;
}

void EditorAssetProfilerService::set_inventory_provider(assets::AssetManager& assets)
{
    set_inventory_provider([&assets]() { return assets.asset_profiler_inventory_on_owner(); });
}

void EditorAssetProfilerService::set_inventory_provider(
    std::function<std::vector<AssetProfilerEntry>()> inventory_provider_on_owner)
{
    m_impl->owner_thread.assert_owner_thread();
    std::lock_guard lock(m_impl->mutex);
    m_impl->inventory_provider = std::move(inventory_provider_on_owner);
    m_impl->inventory_dirty = true;
}

void EditorAssetProfilerService::set_memory_provider(
    std::function<std::pair<assets::ResidencyAccountingSnapshot, assets::ResidencyCost>()>
        memory_provider_on_owner,
    assets::ResolvedAssetMemoryPolicy policy)
{
    m_impl->owner_thread.assert_owner_thread();
    {
        std::lock_guard lock(m_impl->mutex);
        m_impl->memory_provider = std::move(memory_provider_on_owner);
        m_impl->policy = std::move(policy);
    }
    refresh_memory_on_owner();
}

void EditorAssetProfilerService::set_memory_provider(assets::AssetManager& assets,
                                                     assets::ResolvedAssetMemoryPolicy policy)
{
    set_memory_provider([&assets]() { return assets.asset_profiler_memory_on_owner(); },
                        std::move(policy));
}

void EditorAssetProfilerService::set_renderer_statistics_provider(
    std::function<AssetProfilerRendererEstimate()> renderer_provider_on_owner)
{
    m_impl->owner_thread.assert_owner_thread();
    {
        std::lock_guard lock(m_impl->mutex);
        m_impl->renderer_provider = std::move(renderer_provider_on_owner);
        m_impl->renderer_sampled_at.reset();
        m_impl->renderer_sampled_at_ns.reset();
    }
    (void)sample_renderer_on_owner(true);
}

std::unique_ptr<EditorAssetProfilerService> make_editor_asset_profiler_service(bool preview_widget)
{
    if (!preview_widget)
        return nullptr;
    return std::make_unique<EditorAssetProfilerService>();
}

} // namespace noveltea::core
