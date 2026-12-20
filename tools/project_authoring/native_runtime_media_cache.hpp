#pragma once

#include <jsoncons/json.hpp>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::cli {

// Canonical local prepared-media cache budget defaults and user-config bounds.
// Kept aligned with editor/src/shared/video-cache-preferences.ts.
inline constexpr std::uint64_t kDefaultPreparedMediaCacheBudgetBytes =
    2ULL * 1024 * 1024 * 1024; // 2 GiB (2048 MiB)
inline constexpr std::uint64_t kMinPreparedMediaCacheBudgetBytes = 64ULL * 1024 * 1024; // 64 MiB
inline constexpr std::uint64_t kMaxPreparedMediaCacheBudgetBytes =
    64ULL * 1024 * 1024 * 1024; // 64 GiB
inline constexpr int kCurrentPreparedMediaRepresentationVersion = 7;
inline constexpr const char* kCurrentPreparedMediaToolRelease = "ffmpeg-r3";

struct PreparedMediaCacheStats {
    std::uint64_t budget_bytes = kDefaultPreparedMediaCacheBudgetBytes;
    std::uint64_t total_bytes = 0;
    std::uint64_t retained_bytes = 0;
    std::uint64_t freed_bytes = 0;
    std::uint64_t leased_bytes = 0;
    std::uint64_t in_flight_bytes = 0;
    std::uint64_t obsolete_bytes = 0;
    std::uint64_t overshoot_bytes = 0;
    bool overshoot = false;
    std::size_t total_entries = 0;
    std::size_t retained_entries = 0;
    std::size_t evicted_entries = 0;
    std::size_t evicted_obsolete_entries = 0;
    std::size_t protected_leased_entries = 0;
    std::size_t protected_in_flight_entries = 0;
    std::size_t deferred_reclaim_entries = 0;
};

// Move-only RAII lease protecting one prepared-media cache entry against
// budget eviction and manual clearing across processes. Releasing the final
// active lease safely reclaims deferred-clear entries and enforces the cache
// budget without interrupting active work.
class PreparedMediaLease {
public:
    PreparedMediaLease() noexcept;
    ~PreparedMediaLease();
    PreparedMediaLease(PreparedMediaLease&& other) noexcept;
    PreparedMediaLease& operator=(PreparedMediaLease&& other) noexcept;
    PreparedMediaLease(const PreparedMediaLease&) = delete;
    PreparedMediaLease& operator=(const PreparedMediaLease&) = delete;

    [[nodiscard]] bool active() const noexcept;
    [[nodiscard]] const std::string& content_hash() const noexcept;
    void release() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    explicit PreparedMediaLease(std::unique_ptr<Impl> impl);

    friend PreparedMediaLease
    acquire_prepared_media_lease(const std::filesystem::path& cache_root,
                                 const std::string& content_hash,
                                 std::optional<std::uint64_t> budget_bytes);
};

// Move-only RAII guard marking a prepared-media key and optional staging
// directory as actively writing so concurrent eviction or manual clearing
// never deletes in-flight work.
class PreparedMediaInFlightGuard {
public:
    PreparedMediaInFlightGuard() noexcept;
    ~PreparedMediaInFlightGuard();
    PreparedMediaInFlightGuard(PreparedMediaInFlightGuard&& other) noexcept;
    PreparedMediaInFlightGuard& operator=(PreparedMediaInFlightGuard&& other) noexcept;
    PreparedMediaInFlightGuard(const PreparedMediaInFlightGuard&) = delete;
    PreparedMediaInFlightGuard& operator=(const PreparedMediaInFlightGuard&) = delete;

    void release() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    explicit PreparedMediaInFlightGuard(std::unique_ptr<Impl> impl);

    friend PreparedMediaInFlightGuard
    register_prepared_media_in_flight(const std::filesystem::path& cache_root,
                                      const std::string& content_hash,
                                      const std::filesystem::path& staging_dir);
};

template<class Json> [[nodiscard]] bool valid_video_preferences(const Json& preferences)
{
    if (!preferences.is_object() || preferences.size() != 2 || !preferences.contains("maxBytes") ||
        !preferences.at("maxBytes").is_uint64() || !preferences.contains("workingHeight") ||
        !preferences.at("workingHeight").is_uint64())
        return false;
    const auto height = preferences.at("workingHeight").template as<std::uint64_t>();
    return height == 480 || height == 720 || height == 1080 || height == 1440 || height == 2160;
}

template<class Json>
[[nodiscard]] bool valid_background_processing_preferences(const Json& preferences)
{
    if (!preferences.is_object() || preferences.size() != 2 ||
        !preferences.contains("resourcePreset") || !preferences.at("resourcePreset").is_string() ||
        !preferences.contains("paused") || !preferences.at("paused").is_bool())
        return false;
    const auto preset = preferences.at("resourcePreset").template as<std::string>();
    return preset == "low" || preset == "balanced" || preset == "maximum";
}

[[nodiscard]] unsigned resolve_working_video_height();
[[nodiscard]] unsigned resolve_background_ffmpeg_threads();

// Resolve the configured local disk budget from:
// 1. NOVELTEA_PREPARED_MEDIA_CACHE_MAX_BYTES environment override (when valid)
// 2. User config (<NOVELTEA_USER_CONFIG_ROOT or ~/.noveltea>/config.json ->
//    preferences.videoCache.maxBytes)
// 3. kDefaultPreparedMediaCacheBudgetBytes (2 GiB)
[[nodiscard]] std::uint64_t resolve_prepared_media_cache_budget_bytes();

// Disposable local prepared-media cache root beneath cache_root.
[[nodiscard]] std::filesystem::path
prepared_media_cache_dir(const std::filesystem::path& cache_root);

[[nodiscard]] PreparedMediaLease
acquire_prepared_media_lease(const std::filesystem::path& cache_root,
                             const std::string& content_hash,
                             std::optional<std::uint64_t> budget_bytes = std::nullopt);

[[nodiscard]] PreparedMediaInFlightGuard
register_prepared_media_in_flight(const std::filesystem::path& cache_root,
                                  const std::string& content_hash,
                                  const std::filesystem::path& staging_dir = {});

// Best-effort LRU recency update on verified cache hit.
void touch_prepared_media_entry(const std::filesystem::path& entry_dir) noexcept;

// Remove any deferred-reclaim marker when a fresh encode starts for key.
void clear_prepared_media_reclaim_marker(const std::filesystem::path& cache_root,
                                         const std::string& content_hash) noexcept;

// Inspect current prepared-media cache usage without deleting entries.
[[nodiscard]] PreparedMediaCacheStats
inspect_prepared_media_cache(const std::filesystem::path& cache_root,
                             std::optional<std::uint64_t> budget_bytes = std::nullopt,
                             const std::set<std::string>& extra_protected_keys = {});

// Enforce local disk budget when total bytes exceed budget_bytes.
// Eviction ordering:
//   Tier 0: orphaned non-active temporary dirs, corrupt entries, obsolete
//           representation/tool entries
//   Tier 1: verified current entries not in referenced_keys (LRU oldest first)
//   Tier 2: remaining unleased verified entries (LRU oldest first)
// Active leases and in-flight writes are never deleted; if they exceed the
// budget, overshoot=true and overshoot_bytes are reported.
[[nodiscard]] PreparedMediaCacheStats
enforce_prepared_media_cache_budget(const std::filesystem::path& cache_root,
                                    std::optional<std::uint64_t> budget_bytes = std::nullopt,
                                    const std::set<std::string>& referenced_keys = {},
                                    const std::set<std::string>& extra_protected_keys = {});

// Clear disposable prepared-media cache entries while protecting active leases
// and in-flight writes. Protected entries are marked for safe deferred
// reclamation once their active work ends. Never modifies authored Project
// sources, records, or exported packages.
[[nodiscard]] PreparedMediaCacheStats
clear_prepared_media_cache(const std::filesystem::path& cache_root,
                           const std::set<std::string>& extra_protected_keys = {},
                           std::optional<std::uint64_t> budget_bytes = std::nullopt);

// Reclaim any entries previously marked for deferred reclamation whose active
// leases/in-flight work have now ended, then enforce budget_bytes if needed.
[[nodiscard]] PreparedMediaCacheStats
reclaim_deferred_prepared_media_cache(const std::filesystem::path& cache_root,
                                      const std::set<std::string>& extra_protected_keys = {},
                                      std::optional<std::uint64_t> budget_bytes = std::nullopt);

[[nodiscard]] jsoncons::json
prepared_media_cache_stats_to_json(const PreparedMediaCacheStats& stats);

// Handler for editor-native prepared-media cache operations:
//   - "inspect-prepared-media-cache"
//   - "clear-prepared-media-cache"
//   - "prune-prepared-media-cache"
//   - "reclaim-prepared-media-cache"
[[nodiscard]] jsoncons::json
handle_editor_prepared_media_cache_operation(std::string_view operation,
                                             std::string_view request_text);

} // namespace noveltea::cli
