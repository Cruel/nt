#include "noveltea/assets/asset_residency.hpp"

#include "noveltea/core/asset_telemetry.hpp"
#include "noveltea/jobs/owner_thread.hpp"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <limits>
#include <map>
#include <tuple>
#include <utility>

namespace noveltea::assets {
namespace {

using PrefetchCounts = std::map<std::uint64_t, std::uint64_t>;

constexpr std::uint64_t mib(std::uint64_t value) noexcept { return value * 1024u * 1024u; }

ResidencyBudget measured_budget(AssetMemoryTarget target, AssetMemoryPreset preset) noexcept
{
    switch (target) {
    case AssetMemoryTarget::Desktop:
        switch (preset) {
        case AssetMemoryPreset::Low:
            return {.source_bytes = mib(64),
                    .prepared_cpu_bytes = mib(64),
                    .gpu_bytes = mib(640),
                    .audio_bytes = mib(32),
                    .temporary_bytes = mib(32),
                    .warm_prepared_cpu_bytes = 13421772,
                    .warm_gpu_bytes = mib(512),
                    .warm_audio_bytes = 6710886};
        case AssetMemoryPreset::Balanced:
        case AssetMemoryPreset::Custom:
            return {.source_bytes = mib(128),
                    .prepared_cpu_bytes = mib(128),
                    .gpu_bytes = mib(1280),
                    .audio_bytes = mib(64),
                    .temporary_bytes = mib(64),
                    .warm_prepared_cpu_bytes = 40265318,
                    .warm_gpu_bytes = mib(1024),
                    .warm_audio_bytes = 20132659};
        case AssetMemoryPreset::High:
            return {.source_bytes = mib(256),
                    .prepared_cpu_bytes = mib(256),
                    .gpu_bytes = mib(2560),
                    .audio_bytes = mib(128),
                    .temporary_bytes = mib(128),
                    .warm_prepared_cpu_bytes = 107374182,
                    .warm_gpu_bytes = mib(2048),
                    .warm_audio_bytes = 53687091};
        }
        break;
    case AssetMemoryTarget::Android:
        switch (preset) {
        case AssetMemoryPreset::Low:
            return {.source_bytes = mib(48),
                    .prepared_cpu_bytes = mib(48),
                    .gpu_bytes = mib(352),
                    .audio_bytes = mib(24),
                    .temporary_bytes = mib(24),
                    .warm_prepared_cpu_bytes = 7549747,
                    .warm_gpu_bytes = mib(256),
                    .warm_audio_bytes = 3774873};
        case AssetMemoryPreset::Balanced:
        case AssetMemoryPreset::Custom:
            return {.source_bytes = mib(96),
                    .prepared_cpu_bytes = mib(96),
                    .gpu_bytes = mib(704),
                    .audio_bytes = mib(48),
                    .temporary_bytes = mib(48),
                    .warm_prepared_cpu_bytes = 25165824,
                    .warm_gpu_bytes = mib(512),
                    .warm_audio_bytes = 12582912};
        case AssetMemoryPreset::High:
            return {.source_bytes = mib(192),
                    .prepared_cpu_bytes = mib(192),
                    .gpu_bytes = mib(1408),
                    .audio_bytes = mib(96),
                    .temporary_bytes = mib(96),
                    .warm_prepared_cpu_bytes = 70464307,
                    .warm_gpu_bytes = mib(1024),
                    .warm_audio_bytes = 35232153};
        }
        break;
    case AssetMemoryTarget::Web:
        switch (preset) {
        case AssetMemoryPreset::Low:
            return {.source_bytes = mib(32),
                    .prepared_cpu_bytes = mib(32),
                    .gpu_bytes = mib(320),
                    .audio_bytes = mib(16),
                    .temporary_bytes = mib(16),
                    .warm_prepared_cpu_bytes = 3355443,
                    .warm_gpu_bytes = mib(256),
                    .warm_audio_bytes = 1677721};
        case AssetMemoryPreset::Balanced:
        case AssetMemoryPreset::Custom:
            return {.source_bytes = mib(64),
                    .prepared_cpu_bytes = mib(64),
                    .gpu_bytes = mib(640),
                    .audio_bytes = mib(32),
                    .temporary_bytes = mib(32),
                    .warm_prepared_cpu_bytes = 13421772,
                    .warm_gpu_bytes = mib(512),
                    .warm_audio_bytes = 6710886};
        case AssetMemoryPreset::High:
            return {.source_bytes = mib(128),
                    .prepared_cpu_bytes = mib(128),
                    .gpu_bytes = mib(1280),
                    .audio_bytes = mib(64),
                    .temporary_bytes = mib(64),
                    .warm_prepared_cpu_bytes = 40265318,
                    .warm_gpu_bytes = mib(1024),
                    .warm_audio_bytes = 20132659};
        }
        break;
    }
    return {};
}

core::Diagnostic invalid_policy_field(std::string path, std::string message)
{
    return {.code = "assets.invalid_memory_policy",
            .message = std::move(message),
            .source_path = std::move(path)};
}

void add_cost(ResidencyCost& destination, const ResidencyCost& value) noexcept
{
    destination.source_bytes += value.source_bytes;
    destination.prepared_cpu_bytes += value.prepared_cpu_bytes;
    destination.gpu_bytes += value.gpu_bytes;
    destination.audio_bytes += value.audio_bytes;
    destination.temporary_bytes += value.temporary_bytes;
}

void subtract_cost(ResidencyCost& destination, const ResidencyCost& value) noexcept
{
    assert(destination.source_bytes >= value.source_bytes);
    assert(destination.prepared_cpu_bytes >= value.prepared_cpu_bytes);
    assert(destination.gpu_bytes >= value.gpu_bytes);
    assert(destination.audio_bytes >= value.audio_bytes);
    assert(destination.temporary_bytes >= value.temporary_bytes);
    destination.source_bytes -= value.source_bytes;
    destination.prepared_cpu_bytes -= value.prepared_cpu_bytes;
    destination.gpu_bytes -= value.gpu_bytes;
    destination.audio_bytes -= value.audio_bytes;
    destination.temporary_bytes -= value.temporary_bytes;
}

void update_high_water(ResidencyCost& high_water, const ResidencyCost& current) noexcept
{
    high_water.source_bytes = std::max(high_water.source_bytes, current.source_bytes);
    high_water.prepared_cpu_bytes =
        std::max(high_water.prepared_cpu_bytes, current.prepared_cpu_bytes);
    high_water.gpu_bytes = std::max(high_water.gpu_bytes, current.gpu_bytes);
    high_water.audio_bytes = std::max(high_water.audio_bytes, current.audio_bytes);
    high_water.temporary_bytes = std::max(high_water.temporary_bytes, current.temporary_bytes);
}

bool addition_exceeds(std::uint64_t current, std::uint64_t added, std::uint64_t budget) noexcept
{
    return current > budget || added > budget - current;
}

bool resident_addition_exceeds(const ResidencyCost& current, const ResidencyCost& added,
                               const ResidencyBudget& budget) noexcept
{
    return addition_exceeds(current.source_bytes, added.source_bytes, budget.source_bytes) ||
           addition_exceeds(current.prepared_cpu_bytes, added.prepared_cpu_bytes,
                            budget.prepared_cpu_bytes) ||
           addition_exceeds(current.gpu_bytes, added.gpu_bytes, budget.gpu_bytes) ||
           addition_exceeds(current.audio_bytes, added.audio_bytes, budget.audio_bytes);
}

bool resident_over_budget(const ResidencyCost& current, const ResidencyBudget& budget) noexcept
{
    return current.source_bytes > budget.source_bytes ||
           current.prepared_cpu_bytes > budget.prepared_cpu_bytes ||
           current.gpu_bytes > budget.gpu_bytes || current.audio_bytes > budget.audio_bytes;
}

bool warm_over_budget(const ResidencyCost& current, const ResidencyBudget& budget) noexcept
{
    const auto allowance = prefetch_allowance_cost(budget);
    return current.prepared_cpu_bytes > allowance.prepared_cpu_bytes ||
           current.gpu_bytes > allowance.gpu_bytes || current.audio_bytes > allowance.audio_bytes;
}

core::Diagnostic pressure_diagnostic(std::string code, std::string message)
{
    return {.code = std::move(code),
            .message = std::move(message),
            .severity = core::ErrorSeverity::Warning};
}

} // namespace

ResidencyCost prefetch_allowance_cost(const ResidencyBudget& budget) noexcept
{
    return {.prepared_cpu_bytes = budget.warm_prepared_cpu_bytes,
            .gpu_bytes = budget.warm_gpu_bytes,
            .audio_bytes = budget.warm_audio_bytes};
}

bool prefetch_fits_warm_budget(const ResidencyCost& current_warm, const ResidencyCost& added,
                               const ResidencyBudget& budget) noexcept
{
    const auto allowance = prefetch_allowance_cost(budget);
    return !addition_exceeds(current_warm.prepared_cpu_bytes, added.prepared_cpu_bytes,
                             allowance.prepared_cpu_bytes) &&
           !addition_exceeds(current_warm.gpu_bytes, added.gpu_bytes, allowance.gpu_bytes) &&
           !addition_exceeds(current_warm.audio_bytes, added.audio_bytes, allowance.audio_bytes);
}

core::Result<ResolvedAssetMemoryPolicy, core::Diagnostics>
resolve_asset_memory_policy(AssetMemoryTarget target, AssetMemoryPreset preset,
                            const CustomAssetMemoryPolicy& custom)
{
    auto budget = measured_budget(target, preset);
    if (preset == AssetMemoryPreset::Custom) {
        budget.prepared_cpu_bytes = custom.prepared_cpu_bytes.value_or(budget.prepared_cpu_bytes);
        budget.source_bytes = budget.prepared_cpu_bytes;
        budget.gpu_bytes = custom.gpu_bytes.value_or(budget.gpu_bytes);
        budget.audio_bytes = custom.audio_bytes.value_or(budget.audio_bytes);
        budget.temporary_bytes = custom.temporary_bytes.value_or(budget.temporary_bytes);
        budget.warm_prepared_cpu_bytes =
            custom.warm_prepared_cpu_bytes.value_or(budget.warm_prepared_cpu_bytes);
        budget.warm_gpu_bytes = custom.warm_gpu_bytes.value_or(budget.warm_gpu_bytes);
        budget.warm_audio_bytes = custom.warm_audio_bytes.value_or(budget.warm_audio_bytes);
    }

    core::Diagnostics diagnostics;
    if (budget.prepared_cpu_bytes == 0)
        diagnostics.push_back(invalid_policy_field("/assetMemory/custom/preparedCpuBytes",
                                                   "prepared CPU budget must be positive"));
    if (budget.gpu_bytes == 0)
        diagnostics.push_back(
            invalid_policy_field("/assetMemory/custom/gpuBytes", "GPU budget must be positive"));
    if (budget.audio_bytes == 0)
        diagnostics.push_back(invalid_policy_field("/assetMemory/custom/audioBytes",
                                                   "audio budget must be positive"));
    if (budget.temporary_bytes < minimum_temporary_asset_budget_bytes) {
        diagnostics.push_back(
            invalid_policy_field("/assetMemory/custom/temporaryBytes",
                                 "temporary preparation budget must be at least 1 MiB"));
    }
    if (budget.warm_prepared_cpu_bytes > budget.prepared_cpu_bytes) {
        diagnostics.push_back(invalid_policy_field(
            "/assetMemory/custom/warmPreparedCpuBytes",
            "Warm prepared CPU ceiling must not exceed the prepared CPU residency ceiling"));
    }
    if (budget.warm_gpu_bytes > budget.gpu_bytes) {
        diagnostics.push_back(
            invalid_policy_field("/assetMemory/custom/warmGpuBytes",
                                 "Warm GPU ceiling must not exceed the GPU residency ceiling"));
    }
    if (budget.warm_audio_bytes > budget.audio_bytes) {
        diagnostics.push_back(
            invalid_policy_field("/assetMemory/custom/warmAudioBytes",
                                 "Warm audio ceiling must not exceed the audio residency ceiling"));
    }
    if (!diagnostics.empty())
        return core::Result<ResolvedAssetMemoryPolicy, core::Diagnostics>::failure(
            std::move(diagnostics));
    return core::Result<ResolvedAssetMemoryPolicy, core::Diagnostics>::success(
        {.target = target, .preset = preset, .budget = budget});
}

const char* asset_memory_target_name(AssetMemoryTarget target) noexcept
{
    switch (target) {
    case AssetMemoryTarget::Desktop:
        return "desktop";
    case AssetMemoryTarget::Android:
        return "android";
    case AssetMemoryTarget::Web:
        return "web";
    }
    return "desktop";
}

const char* asset_memory_preset_name(AssetMemoryPreset preset) noexcept
{
    switch (preset) {
    case AssetMemoryPreset::Low:
        return "low";
    case AssetMemoryPreset::Balanced:
        return "balanced";
    case AssetMemoryPreset::High:
        return "high";
    case AssetMemoryPreset::Custom:
        return "custom";
    }
    return "balanced";
}

struct AssetResidencyManager::Impl : std::enable_shared_from_this<Impl> {
    struct ResidentRecord {
        AssetCacheKey key;
        ResidencyCost cost;
        std::shared_ptr<ResidentAssetControl> control;
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
        AssetRequestReason request_origin = AssetRequestReason::Demand;
        std::uint64_t reload_count = 0;
#endif
        std::uint64_t pin_count = 0;
        std::uint64_t last_use = 0;
    };

    struct ReservationRecord {
        PreparationReservationId id;
        ResidencyCost cost;
        AssetRequestReason reason = AssetRequestReason::Demand;
    };

    explicit Impl(ResolvedAssetMemoryPolicy configured_policy,
                  core::AssetTelemetrySink* telemetry_sink,
                  jobs::JobExecutionMode configured_execution_mode)
        : policy(configured_policy), budget(configured_policy.budget), telemetry(telemetry_sink),
          execution_mode(configured_execution_mode)
    {
        record_memory_policy_resolved();
    }

    ~Impl()
    {
        owner_thread.assert_owner_thread();
        while (!residents.empty())
            evict_record(residents.begin(), ResidencyEvictionReason::ExplicitRelease);
        reservations.clear();
    }

    void assert_owner() const noexcept { owner_thread.assert_owner_thread(); }

    void record_memory_policy_resolved() noexcept
    {
        if (telemetry == nullptr)
            return;
        telemetry->record({.timestamp = std::chrono::steady_clock::now(),
                           .kind = core::AssetTelemetryEventKind::MemoryPolicyResolved,
                           .execution_mode = execution_mode,
                           .cache_key = std::nullopt,
                           .job_id = {},
                           .request_id = {},
                           .prefetch_generation = {},
                           .request_reason = std::nullopt,
                           .job_priority = std::nullopt,
                           .memory = accounting.current,
                           .compressed_bytes = 0,
                           .uncompressed_bytes = 0,
                           .duration = {},
                           .diagnostic_code = {},
                           .eviction_reason = std::nullopt,
                           .memory_policy = policy});
    }

    [[nodiscard]] ResidencyClass classification(const ResidentRecord& record) const noexcept
    {
        if (record.pin_count > 0)
            return ResidencyClass::Pinned;
        const auto interests = prefetch_interests.find(record.key);
        if (interests != prefetch_interests.end() && !interests->second.empty())
            return ResidencyClass::Warm;
        return ResidencyClass::Cold;
    }

    void
    record_telemetry(core::AssetTelemetryEventKind kind, const AssetCacheKey* key = nullptr,
                     std::string diagnostic_code = {},
                     std::optional<ResidencyEvictionReason> eviction_reason = std::nullopt) noexcept
    {
        if (telemetry == nullptr)
            return;
        core::AssetTelemetryEvent event{
            .timestamp = std::chrono::steady_clock::now(),
            .kind = kind,
            .execution_mode = execution_mode,
            .cache_key = std::nullopt,
            .job_id = {},
            .request_id = {},
            .prefetch_generation = {},
            .request_reason = std::nullopt,
            .job_priority = std::nullopt,
            .memory = accounting.current,
            .compressed_bytes = 0,
            .uncompressed_bytes = 0,
            .duration = {},
            .diagnostic_code = std::move(diagnostic_code),
            .eviction_reason = eviction_reason,
            .memory_policy = std::nullopt,
        };
        if (key != nullptr)
            event.cache_key = *key;
        telemetry->record(std::move(event));
    }

    void add_accounting(const ResidencyCost& cost) noexcept
    {
        add_cost(accounting.current, cost);
        update_high_water(accounting.high_water, accounting.current);
    }

    void subtract_accounting(const ResidencyCost& cost) noexcept
    {
        subtract_cost(accounting.current, cost);
    }

    void notify_accounting_change() noexcept
    {
        if (telemetry != nullptr)
            telemetry->record_accounting_change(accounting);
    }

    void release_reservation(PreparationReservationId id) noexcept
    {
        assert_owner();
        const auto found = reservations.find(id.value);
        if (found == reservations.end())
            return;
        subtract_accounting(found->second.cost);
        reservations.erase(found);
        if (arbitrated_expansion_reservation == id.value)
            arbitrated_expansion_reservation.reset();
        if (telemetry != nullptr)
            telemetry->record_inventory_maybe_changed();
        notify_accounting_change();
    }

    using ResidentIterator = std::map<AssetCacheKey, ResidentRecord>::iterator;

    [[nodiscard]] ResidencyCost warm_cost() const noexcept
    {
        ResidencyCost result;
        for (const auto& [_, record] : residents) {
            if (classification(record) == ResidencyClass::Warm)
                add_cost(result, record.cost);
        }
        return result;
    }

    [[nodiscard]] ResidentIterator eviction_candidate(bool warm_only = false,
                                                      const AssetCacheKey* excluded = nullptr)
    {
        ResidentIterator best = residents.end();
        auto rank = [this](const ResidentRecord& record) {
            switch (classification(record)) {
            case ResidencyClass::Cold:
                return 0;
            case ResidencyClass::Warm:
                return 1;
            case ResidencyClass::Pinned:
                return 2;
            }
            return 2;
        };
        for (auto it = residents.begin(); it != residents.end(); ++it) {
            if (excluded != nullptr && it->first == *excluded)
                continue;
            if (it->second.pin_count > 0)
                continue;
            if (warm_only && classification(it->second) != ResidencyClass::Warm)
                continue;
            if (best == residents.end()) {
                best = it;
                continue;
            }
            const auto left = std::tuple{rank(it->second), it->second.last_use,
                                         std::numeric_limits<std::uint64_t>::max() -
                                             it->second.cost.resident_bytes(),
                                         it->second.key};
            const auto right = std::tuple{rank(best->second), best->second.last_use,
                                          std::numeric_limits<std::uint64_t>::max() -
                                              best->second.cost.resident_bytes(),
                                          best->second.key};
            if (left < right)
                best = it;
        }
        return best;
    }

    AssetCacheKey evict_record(ResidentIterator found, ResidencyEvictionReason reason) noexcept
    {
        assert_owner();
        AssetCacheKey key = found->second.key;
        ResidencyCost cost = found->second.cost;
        auto control = std::move(found->second.control);
        prefetch_interests.erase(key);
        residents.erase(found);
        subtract_accounting(cost);
        notify_accounting_change();
        if (control != nullptr) {
            control->assert_owner_thread();
            control->destroy_on_owner(reason);
        }
        record_telemetry(core::AssetTelemetryEventKind::Evicted, &key, {}, reason);
        if (telemetry != nullptr)
            telemetry->record_inventory_maybe_changed();
        return key;
    }

    [[nodiscard]] ResidencyEvictionResult enforce_budgets() noexcept
    {
        assert_owner();
        ResidencyEvictionResult result;
        while (resident_over_budget(accounting.current, budget)) {
            auto candidate = eviction_candidate();
            if (candidate == residents.end())
                break;
            result.evicted.push_back(
                evict_record(candidate, ResidencyEvictionReason::BudgetPressure));
        }
        while (warm_over_budget(warm_cost(), budget)) {
            auto candidate = eviction_candidate(true);
            if (candidate == residents.end())
                break;
            result.evicted.push_back(
                evict_record(candidate, ResidencyEvictionReason::BudgetPressure));
        }
        result.accounting = accounting;
        return result;
    }

    jobs::OwnerThreadGuard owner_thread;
    ResolvedAssetMemoryPolicy policy;
    ResidencyBudget budget;
    core::AssetTelemetrySink* telemetry = nullptr;
    jobs::JobExecutionMode execution_mode = jobs::JobExecutionMode::Cooperative;
    ResidencyAccountingSnapshot accounting;
    std::map<AssetCacheKey, ResidentRecord> residents;
    std::map<AssetCacheKey, PrefetchCounts> prefetch_interests;
    std::map<std::uint64_t, ReservationRecord> reservations;
    std::optional<std::uint64_t> arbitrated_expansion_reservation;
    std::uint64_t next_reservation_id = 1;
    std::uint64_t use_clock = 0;
};

namespace {

class PreparationReservationControlImpl final : public PreparationReservationControl {
public:
    PreparationReservationControlImpl(std::shared_ptr<AssetResidencyManager::Impl> owner,
                                      PreparationReservationId id, ResidencyCost cost)
        : m_owner(std::move(owner)), m_id(id), m_cost(cost)
    {
    }

    void assert_owner_thread() const noexcept override { m_owner->assert_owner(); }
    [[nodiscard]] PreparationReservationId id_on_owner() const noexcept override { return m_id; }
    [[nodiscard]] ResidencyCost cost_on_owner() const noexcept override { return m_cost; }
    void set_cost_on_owner(ResidencyCost cost) noexcept override { m_cost = cost; }
    void release_on_owner() noexcept override
    {
        if (m_released)
            return;
        m_owner->release_reservation(m_id);
        m_released = true;
    }

private:
    std::shared_ptr<AssetResidencyManager::Impl> m_owner;
    PreparationReservationId m_id;
    ResidencyCost m_cost;
    bool m_released = false;
};

class ReservationPinControlImpl final : public ReservationPinControl {
public:
    ReservationPinControlImpl(std::shared_ptr<AssetResidencyManager::Impl> owner, AssetCacheKey key)
        : m_owner(std::move(owner)), m_key(std::move(key))
    {
    }

    void assert_owner_thread() const noexcept override { m_owner->assert_owner(); }
    [[nodiscard]] const AssetCacheKey& cache_key_on_owner() const noexcept override
    {
        return m_key;
    }
    void release_on_owner() noexcept override
    {
        if (m_released)
            return;
        const auto found = m_owner->residents.find(m_key);
        if (found != m_owner->residents.end()) {
            assert(found->second.pin_count > 0);
            --found->second.pin_count;
            m_owner->record_telemetry(core::AssetTelemetryEventKind::PinReleased, &m_key);
            (void)m_owner->enforce_budgets();
        }
        m_released = true;
    }

private:
    std::shared_ptr<AssetResidencyManager::Impl> m_owner;
    AssetCacheKey m_key;
    bool m_released = false;
};

} // namespace

AssetResidencyManager::AssetResidencyManager(ResidencyBudget budget,
                                             core::AssetTelemetrySink* telemetry,
                                             jobs::JobExecutionMode execution_mode)
    : AssetResidencyManager(ResolvedAssetMemoryPolicy{.target = AssetMemoryTarget::Desktop,
                                                      .preset = AssetMemoryPreset::Custom,
                                                      .budget = budget},
                            telemetry, execution_mode)
{
}

AssetResidencyManager::AssetResidencyManager(ResolvedAssetMemoryPolicy policy,
                                             core::AssetTelemetrySink* telemetry,
                                             jobs::JobExecutionMode execution_mode)
    : m_impl(std::make_shared<Impl>(policy, telemetry, execution_mode))
{
}

AssetResidencyManager::~AssetResidencyManager() = default;
AssetResidencyManager::AssetResidencyManager(AssetResidencyManager&&) noexcept = default;
AssetResidencyManager& AssetResidencyManager::operator=(AssetResidencyManager&&) noexcept = default;

PreparationReservationResult
AssetResidencyManager::reserve_preparation_on_owner(ResidencyCost cost,
                                                    AssetRequestReason reason) noexcept
{
    m_impl->assert_owner();
    const auto current_temporary = m_impl->accounting.current.temporary_bytes;
    const bool exceeds =
        addition_exceeds(current_temporary, cost.temporary_bytes, m_impl->budget.temporary_bytes);
    const bool individually_oversized = cost.temporary_bytes > m_impl->budget.temporary_bytes;
    if (exceeds && current_temporary != 0) {
        if (reason == AssetRequestReason::Prefetch) {
            if (individually_oversized) {
                m_impl->record_telemetry(core::AssetTelemetryEventKind::BudgetPressure, nullptr,
                                         "assets.oversized_prefetch_preparation_deferred");
                return {
                    .admission = ResidencyAdmission::Deferred,
                    .reservation = std::nullopt,
                    .diagnostics = {pressure_diagnostic(
                        "assets.oversized_prefetch_preparation_deferred",
                        "oversized prefetch preparation waits for exclusive temporary memory")}};
            }
            m_impl->record_telemetry(core::AssetTelemetryEventKind::BudgetPressure, nullptr,
                                     "assets.prefetch_preparation_rejected");
            return {.admission = ResidencyAdmission::RejectedPrefetch,
                    .reservation = std::nullopt,
                    .diagnostics = {pressure_diagnostic(
                        "assets.prefetch_preparation_rejected",
                        "prefetch preparation would exceed the temporary asset budget")}};
        }
        m_impl->record_telemetry(core::AssetTelemetryEventKind::BudgetPressure, nullptr,
                                 "assets.preparation_deferred");
        return {.admission = ResidencyAdmission::Deferred,
                .reservation = std::nullopt,
                .diagnostics = {pressure_diagnostic(
                    "assets.preparation_deferred",
                    "mandatory asset preparation is deferred until temporary memory is released")}};
    }

    if (m_impl->next_reservation_id == 0) {
        return {
            .admission = ResidencyAdmission::Deferred,
            .reservation = std::nullopt,
            .diagnostics = {{.code = "assets.preparation_reservation_id_exhausted",
                             .message = "asset preparation reservation ID space is exhausted"}}};
    }
    const PreparationReservationId id{m_impl->next_reservation_id++};
    m_impl->reservations.emplace(id.value,
                                 Impl::ReservationRecord{.id = id, .cost = cost, .reason = reason});
    m_impl->add_accounting(cost);
    m_impl->notify_accounting_change();
    if (m_impl->telemetry != nullptr)
        m_impl->telemetry->record_inventory_maybe_changed();

    const ResidencyAdmission admission =
        exceeds ? ResidencyAdmission::AdmittedOverBudget : ResidencyAdmission::Admitted;
    core::Diagnostics diagnostics;
    if (exceeds) {
        const bool prefetch = reason == AssetRequestReason::Prefetch;
        diagnostics.push_back(pressure_diagnostic(
            prefetch ? "assets.oversized_prefetch_preparation"
                     : "assets.oversized_mandatory_preparation",
            prefetch ? "prefetch preparation exceeds the temporary budget and is admitted serially"
                     : "mandatory asset preparation exceeds the temporary budget and is admitted "
                       "serially"));
        m_impl->record_telemetry(core::AssetTelemetryEventKind::BudgetPressure, nullptr,
                                 diagnostics.front().code);
    }
    auto control = std::make_unique<PreparationReservationControlImpl>(m_impl, id, cost);
    return {.admission = admission,
            .reservation = PreparationReservation::from_control_on_owner(std::move(control)),
            .diagnostics = std::move(diagnostics)};
}

PreparationReservationResizeResult AssetResidencyManager::resize_preparation_on_owner(
    PreparationReservation& reservation, ResidencyCost cost, AssetRequestReason reason) noexcept
{
    m_impl->assert_owner();
    if (!reservation) {
        return {.admission = ResidencyAdmission::Deferred,
                .diagnostics = {
                    {.code = "assets.preparation_resize_missing_reservation",
                     .message = "preparation reservation resize requires a live reservation"}}};
    }
    const auto found = m_impl->reservations.find(reservation.id().value);
    if (found == m_impl->reservations.end()) {
        return {.admission = ResidencyAdmission::Deferred,
                .diagnostics = {{.code = "assets.preparation_resize_missing_reservation",
                                 .message = "preparation reservation is no longer registered"}}};
    }

    const ResidencyCost previous = found->second.cost;
    const std::uint64_t other_temporary =
        m_impl->accounting.current.temporary_bytes - previous.temporary_bytes;
    const bool exceeds =
        addition_exceeds(other_temporary, cost.temporary_bytes, m_impl->budget.temporary_bytes);
    const bool individually_oversized = cost.temporary_bytes > m_impl->budget.temporary_bytes;
    if (exceeds && reason == AssetRequestReason::Prefetch && other_temporary != 0) {
        if (individually_oversized) {
            m_impl->record_telemetry(core::AssetTelemetryEventKind::BudgetPressure, nullptr,
                                     "assets.oversized_prefetch_preparation_resize_deferred");
            return {.admission = ResidencyAdmission::Deferred,
                    .diagnostics = {
                        pressure_diagnostic("assets.oversized_prefetch_preparation_resize_deferred",
                                            "oversized prefetch preparation expansion waits for "
                                            "exclusive temporary memory")}};
        }
        m_impl->record_telemetry(core::AssetTelemetryEventKind::BudgetPressure, nullptr,
                                 "assets.prefetch_preparation_resize_rejected");
        return {.admission = ResidencyAdmission::RejectedPrefetch,
                .diagnostics = {pressure_diagnostic(
                    "assets.prefetch_preparation_resize_rejected",
                    "prefetch preparation expansion would exceed the temporary asset budget")}};
    }
    if (exceeds && other_temporary != 0) {
        const auto arbitration_owner = m_impl->arbitrated_expansion_reservation;
        if (arbitration_owner && *arbitration_owner != reservation.id().value) {
            m_impl->record_telemetry(core::AssetTelemetryEventKind::BudgetPressure, nullptr,
                                     "assets.preparation_resize_deferred");
            return {.admission = ResidencyAdmission::Deferred,
                    .diagnostics = {pressure_diagnostic(
                        "assets.preparation_resize_deferred",
                        "mandatory preparation expansion is parked behind the active expansion "
                        "arbiter")}};
        }
        m_impl->arbitrated_expansion_reservation = reservation.id().value;
    }

    m_impl->subtract_accounting(previous);
    found->second.cost = cost;
    found->second.reason = reason;
    m_impl->add_accounting(cost);
    m_impl->notify_accounting_change();
    reservation.set_cost_on_owner(cost);
    if (m_impl->telemetry != nullptr)
        m_impl->telemetry->record_inventory_maybe_changed();

    if (!exceeds && m_impl->arbitrated_expansion_reservation == reservation.id().value)
        m_impl->arbitrated_expansion_reservation.reset();

    core::Diagnostics diagnostics;
    if (exceeds) {
        const bool arbitrated = other_temporary != 0;
        const bool prefetch = reason == AssetRequestReason::Prefetch;
        diagnostics.push_back(pressure_diagnostic(
            arbitrated ? "assets.preparation_resize_arbitrated"
            : prefetch ? "assets.oversized_prefetch_preparation_resize"
                       : "assets.oversized_mandatory_preparation_resize",
            arbitrated
                ? "mandatory preparation expansion exceeds the temporary budget and was selected "
                  "as the sole active expansion arbiter"
            : prefetch
                ? "prefetch preparation expansion exceeds the temporary budget and is admitted "
                  "serially"
                : "mandatory preparation expansion exceeds the temporary budget and is admitted "
                  "serially"));
        m_impl->record_telemetry(core::AssetTelemetryEventKind::BudgetPressure, nullptr,
                                 diagnostics.front().code);
    }
    return {.admission =
                exceeds ? ResidencyAdmission::AdmittedOverBudget : ResidencyAdmission::Admitted,
            .diagnostics = std::move(diagnostics)};
}

core::DiagnosticResult<void>
AssetResidencyManager::ensure_strict_capacity_on_owner(const AssetCacheKey& key, ResidencyCost cost,
                                                       AssetRequestReason reason) noexcept
{
    m_impl->assert_owner();
    cost.temporary_bytes = 0;
    const bool prefetch = reason == AssetRequestReason::Prefetch;
    const auto reject = [&]() {
        m_impl->record_telemetry(core::AssetTelemetryEventKind::BudgetPressure, &key,
                                 "assets.strict_residency_over_budget");
        return core::DiagnosticResult<void>::failure(
            {.code = "assets.strict_residency_over_budget",
             .message =
                 "Asset cannot fit the resident memory budget without evicting pinned resources."});
    };
    if (resident_addition_exceeds({}, cost, m_impl->budget) ||
        (prefetch && !prefetch_fits_warm_budget(m_impl->warm_cost(), cost, m_impl->budget)))
        return reject();
    while (resident_addition_exceeds(m_impl->accounting.current, cost, m_impl->budget)) {
        auto candidate = m_impl->eviction_candidate();
        if (candidate == m_impl->residents.end() ||
            (prefetch && m_impl->classification(candidate->second) != ResidencyClass::Cold))
            return reject();
        (void)m_impl->evict_record(candidate, ResidencyEvictionReason::BudgetPressure);
    }
    return core::DiagnosticResult<void>::success();
}

ResidencyAdmissionResult
AssetResidencyManager::admit_on_owner(ResidencyAdmissionRequest request) noexcept
{
    m_impl->assert_owner();
    ResidencyCost committed = request.estimated_cost;
    committed.temporary_bytes = 0;
    if (!request.cache_key.valid() || request.resident_control == nullptr) {
        return {
            .admission = ResidencyAdmission::Deferred,
            .committed_cost = {},
            .diagnostics = {{.code = "assets.invalid_residency_admission",
                             .message = "residency admission requires a valid key and control"}}};
    }
    const auto existing = m_impl->residents.find(request.cache_key);
    if (existing != m_impl->residents.end()) {
        return {.admission = ResidencyAdmission::Admitted,
                .committed_cost = existing->second.cost,
                .diagnostics = {}};
    }

    if (request.strict_budget) {
        auto capacity =
            ensure_strict_capacity_on_owner(request.cache_key, committed, request.reason);
        if (!capacity)
            return {.admission = request.reason == AssetRequestReason::Prefetch
                                     ? ResidencyAdmission::RejectedPrefetch
                                     : ResidencyAdmission::Deferred,
                    .committed_cost = {},
                    .diagnostics = {capacity.error()}};
    }

    if (request.reason == AssetRequestReason::Prefetch) {
        if (!prefetch_fits_warm_budget(m_impl->warm_cost(), committed, m_impl->budget)) {
            m_impl->record_telemetry(core::AssetTelemetryEventKind::BudgetPressure,
                                     &request.cache_key, "assets.prefetch_residency_rejected");
            return {.admission = ResidencyAdmission::RejectedPrefetch,
                    .committed_cost = {},
                    .diagnostics = {
                        pressure_diagnostic("assets.prefetch_residency_rejected",
                                            "prefetch residency would exceed the Warm residency "
                                            "allowance")}};
        }

        // Prefetch may reclaim ordinary Cold cache residency, but it must not displace another
        // Warm speculative interest merely to admit itself. This lets prediction-plan
        // reconciliation replace obsolete Warm work once the old ticket has been released while
        // preserving the configured Warm allowance as the speculative memory boundary.
        while (resident_addition_exceeds(m_impl->accounting.current, committed, m_impl->budget)) {
            auto candidate = m_impl->eviction_candidate();
            if (candidate == m_impl->residents.end() ||
                m_impl->classification(candidate->second) != ResidencyClass::Cold)
                break;
            (void)m_impl->evict_record(candidate, ResidencyEvictionReason::BudgetPressure);
        }
        if (resident_addition_exceeds(m_impl->accounting.current, committed, m_impl->budget)) {
            m_impl->record_telemetry(core::AssetTelemetryEventKind::BudgetPressure,
                                     &request.cache_key, "assets.prefetch_residency_rejected");
            return {.admission = ResidencyAdmission::RejectedPrefetch,
                    .committed_cost = {},
                    .diagnostics = {
                        pressure_diagnostic("assets.prefetch_residency_rejected",
                                            "prefetch residency would exceed an asset memory "
                                            "budget after eligible Cold eviction")}};
        }
    }

    while (resident_addition_exceeds(m_impl->accounting.current, committed, m_impl->budget)) {
        auto candidate = m_impl->eviction_candidate();
        if (candidate == m_impl->residents.end())
            break;
        (void)m_impl->evict_record(candidate, ResidencyEvictionReason::BudgetPressure);
    }

    const bool over_budget =
        resident_addition_exceeds(m_impl->accounting.current, committed, m_impl->budget);
    Impl::ResidentRecord record{
        .key = request.cache_key,
        .cost = committed,
        .control = std::move(request.resident_control),
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
        .request_origin = request.profiler_request_origin,
        .reload_count = request.profiler_reload_count,
#endif
        .pin_count = 0,
        .last_use = ++m_impl->use_clock,
    };
    m_impl->residents.emplace(record.key, std::move(record));
    m_impl->add_accounting(committed);
    m_impl->notify_accounting_change();
    if (m_impl->telemetry != nullptr)
        m_impl->telemetry->record_inventory_maybe_changed();

    core::Diagnostics diagnostics;
    if (over_budget) {
        diagnostics.push_back(pressure_diagnostic(
            "assets.mandatory_residency_over_budget",
            "mandatory resident asset exceeds configured memory budgets after eligible eviction"));
        m_impl->record_telemetry(core::AssetTelemetryEventKind::BudgetPressure, &request.cache_key,
                                 diagnostics.front().code);
    }
    return {.admission =
                over_budget ? ResidencyAdmission::AdmittedOverBudget : ResidencyAdmission::Admitted,
            .committed_cost = committed,
            .diagnostics = std::move(diagnostics)};
}

ResidencyAdmissionResult
AssetResidencyManager::enrich_resident_on_owner(const AssetCacheKey& cache_key,
                                                ResidencyCost additional_cost,
                                                AssetRequestReason reason) noexcept
{
    m_impl->assert_owner();
    additional_cost.temporary_bytes = 0;
    const auto resident = m_impl->residents.find(cache_key);
    if (resident == m_impl->residents.end()) {
        return {.admission = ResidencyAdmission::Deferred,
                .committed_cost = {},
                .diagnostics = {{.code = "assets.enrichment_resident_missing",
                                 .message = "resident asset disappeared before enrichment"}}};
    }

    if (reason == AssetRequestReason::Prefetch) {
        auto warm = m_impl->warm_cost();
        if (m_impl->prefetch_interests.contains(cache_key) &&
            m_impl->classification(resident->second) != ResidencyClass::Warm) {
            add_cost(warm, resident->second.cost);
        }
        if (resident_addition_exceeds(m_impl->accounting.current, additional_cost,
                                      m_impl->budget) ||
            !prefetch_fits_warm_budget(warm, additional_cost, m_impl->budget)) {
            m_impl->record_telemetry(core::AssetTelemetryEventKind::BudgetPressure, &cache_key,
                                     "assets.prefetch_enrichment_rejected");
            return {.admission = ResidencyAdmission::RejectedPrefetch,
                    .committed_cost = resident->second.cost,
                    .diagnostics = {pressure_diagnostic(
                        "assets.prefetch_enrichment_rejected",
                        "prefetch enrichment would exceed an asset memory budget or the Warm "
                        "residency allowance")}};
        }
    }

    while (resident_addition_exceeds(m_impl->accounting.current, additional_cost, m_impl->budget)) {
        auto candidate = m_impl->eviction_candidate(false, &cache_key);
        if (candidate == m_impl->residents.end())
            break;
        (void)m_impl->evict_record(candidate, ResidencyEvictionReason::BudgetPressure);
    }

    const bool over_budget =
        resident_addition_exceeds(m_impl->accounting.current, additional_cost, m_impl->budget);
    const ResidencyCost previous = resident->second.cost;
    ResidencyCost committed = previous;
    add_cost(committed, additional_cost);
    m_impl->subtract_accounting(previous);
    resident->second.cost = committed;
    m_impl->add_accounting(committed);
    m_impl->notify_accounting_change();
    if (m_impl->telemetry != nullptr)
        m_impl->telemetry->record_inventory_maybe_changed();

    core::Diagnostics diagnostics;
    if (over_budget) {
        diagnostics.push_back(pressure_diagnostic(
            "assets.mandatory_enrichment_over_budget",
            "mandatory resident enrichment exceeds configured memory budgets after eligible "
            "eviction"));
        m_impl->record_telemetry(core::AssetTelemetryEventKind::BudgetPressure, &cache_key,
                                 diagnostics.front().code);
    }
    return {.admission =
                over_budget ? ResidencyAdmission::AdmittedOverBudget : ResidencyAdmission::Admitted,
            .committed_cost = committed,
            .diagnostics = std::move(diagnostics)};
}

core::Result<ReservationPin, core::Diagnostic>
AssetResidencyManager::pin_resident_on_owner(const AssetCacheKey& cache_key) noexcept
{
    m_impl->assert_owner();
    if (!retain_pin_on_owner(cache_key)) {
        return core::Result<ReservationPin, core::Diagnostic>::failure(
            {.code = "assets.pin_missing_resident",
             .message = "cannot pin an asset that is not resident"});
    }
    return core::Result<ReservationPin, core::Diagnostic>::success(
        ReservationPin::from_control_on_owner(
            std::make_unique<ReservationPinControlImpl>(m_impl, cache_key)));
}

bool AssetResidencyManager::retain_pin_on_owner(const AssetCacheKey& cache_key) noexcept
{
    m_impl->assert_owner();
    const auto found = m_impl->residents.find(cache_key);
    if (found == m_impl->residents.end())
        return false;
    ++found->second.pin_count;
    found->second.last_use = ++m_impl->use_clock;
    m_impl->record_telemetry(core::AssetTelemetryEventKind::PinAdded, &cache_key);
    return true;
}

void AssetResidencyManager::release_pin_on_owner(const AssetCacheKey& cache_key) noexcept
{
    m_impl->assert_owner();
    const auto found = m_impl->residents.find(cache_key);
    if (found == m_impl->residents.end())
        return;
    assert(found->second.pin_count > 0);
    --found->second.pin_count;
    m_impl->record_telemetry(core::AssetTelemetryEventKind::PinReleased, &cache_key);
    (void)m_impl->enforce_budgets();
}

bool AssetResidencyManager::resident_on_owner(const AssetCacheKey& cache_key) const noexcept
{
    m_impl->assert_owner();
    return m_impl->residents.contains(cache_key);
}

std::optional<ResidencyClass>
AssetResidencyManager::classification_on_owner(const AssetCacheKey& cache_key) const noexcept
{
    m_impl->assert_owner();
    const auto found = m_impl->residents.find(cache_key);
    if (found == m_impl->residents.end())
        return std::nullopt;
    return m_impl->classification(found->second);
}

void AssetResidencyManager::mark_used_on_owner(const AssetCacheKey& cache_key) noexcept
{
    m_impl->assert_owner();
    const auto found = m_impl->residents.find(cache_key);
    if (found != m_impl->residents.end())
        found->second.last_use = ++m_impl->use_clock;
}

bool AssetResidencyManager::attach_prefetch_interest_on_owner(
    const AssetCacheKey& cache_key, PrefetchGenerationId generation) noexcept
{
    m_impl->assert_owner();
    if (!cache_key.valid() || !generation.valid())
        return false;
    const auto resident = m_impl->residents.find(cache_key);
    if (resident != m_impl->residents.end() &&
        m_impl->classification(resident->second) == ResidencyClass::Cold &&
        !prefetch_fits_warm_budget(m_impl->warm_cost(), resident->second.cost, m_impl->budget)) {
        m_impl->record_telemetry(core::AssetTelemetryEventKind::BudgetPressure, &cache_key,
                                 "assets.prefetch_allowance_exceeded");
        return false;
    }
    ++m_impl->prefetch_interests[cache_key][generation.value];
    if (m_impl->telemetry != nullptr)
        m_impl->telemetry->record_inventory_maybe_changed();
    return true;
}

void AssetResidencyManager::release_prefetch_interest_on_owner(
    const AssetCacheKey& cache_key, PrefetchGenerationId generation) noexcept
{
    m_impl->assert_owner();
    const auto key_found = m_impl->prefetch_interests.find(cache_key);
    if (key_found == m_impl->prefetch_interests.end())
        return;
    const auto generation_found = key_found->second.find(generation.value);
    if (generation_found == key_found->second.end())
        return;
    if (--generation_found->second == 0)
        key_found->second.erase(generation_found);
    if (key_found->second.empty())
        m_impl->prefetch_interests.erase(key_found);
    if (m_impl->telemetry != nullptr)
        m_impl->telemetry->record_inventory_maybe_changed();
}

ResidencyEvictionResult AssetResidencyManager::enforce_budgets_on_owner() noexcept
{
    return m_impl->enforce_budgets();
}

bool AssetResidencyManager::evict_on_owner(const AssetCacheKey& cache_key,
                                           ResidencyEvictionReason reason) noexcept
{
    m_impl->assert_owner();
    const auto found = m_impl->residents.find(cache_key);
    if (found == m_impl->residents.end() || found->second.pin_count > 0)
        return false;
    (void)m_impl->evict_record(found, reason);
    return true;
}

ResidencyAccountingSnapshot AssetResidencyManager::accounting_on_owner() const noexcept
{
    m_impl->assert_owner();
    return m_impl->accounting;
}

ResidencyCost AssetResidencyManager::warm_cost_on_owner() const noexcept
{
    m_impl->assert_owner();
    return m_impl->warm_cost();
}

ResolvedAssetMemoryPolicy AssetResidencyManager::policy_on_owner() const noexcept
{
    m_impl->assert_owner();
    return m_impl->policy;
}

ResidencyEvictionResult
AssetResidencyManager::reconfigure_policy_on_owner(ResolvedAssetMemoryPolicy policy) noexcept
{
    m_impl->assert_owner();
    m_impl->policy = std::move(policy);
    m_impl->budget = m_impl->policy.budget;
    auto result = m_impl->enforce_budgets();
    m_impl->accounting.high_water = m_impl->accounting.current;
    result.accounting = m_impl->accounting;
    m_impl->record_memory_policy_resolved();
    if (m_impl->telemetry != nullptr) {
        m_impl->telemetry->record_inventory_maybe_changed();
        m_impl->telemetry->record_accounting_change(m_impl->accounting);
    }
    return result;
}

#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
std::vector<ResidencyProfilerRecord> AssetResidencyManager::profiler_records_on_owner() const
{
    m_impl->assert_owner();
    std::vector<ResidencyProfilerRecord> result;
    result.reserve(m_impl->residents.size());
    for (const auto& [_, record] : m_impl->residents) {
        result.push_back({.cache_key = record.key,
                          .committed_cost = record.cost,
                          .request_origin = record.request_origin,
                          .reload_count = record.reload_count,
                          .pin_count = record.pin_count,
                          .classification = m_impl->classification(record),
                          .last_use_order = record.last_use});
    }
    return result;
}
#endif

} // namespace noveltea::assets
