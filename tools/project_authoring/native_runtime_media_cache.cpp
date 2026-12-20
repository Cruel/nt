#include "native_runtime_media_cache.hpp"
#include "native_runtime_paths.hpp"
#include "noveltea/core/json_access.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <process.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace noveltea::cli {
namespace {
namespace fs = std::filesystem;
using Json = jsoncons::json;
namespace json_access = core::json_access;

constexpr std::uintmax_t kMaxUserConfigBytes = 1024ull * 1024;
constexpr std::uintmax_t kMaxCacheMetadataBytes = 4ull * 1024 * 1024;

[[nodiscard]] bool is_hex64(std::string_view value) noexcept
{
    if (value.size() != 64)
        return false;
    for (const char ch : value) {
        const bool ok = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
        if (!ok)
            return false;
    }
    return true;
}

[[nodiscard]] std::uint64_t current_pid() noexcept
{
#if defined(_WIN32)
    return static_cast<std::uint64_t>(_getpid());
#else
    return static_cast<std::uint64_t>(::getpid());
#endif
}

[[nodiscard]] std::uint64_t next_token_id() noexcept
{
    static std::atomic<std::uint64_t> counter{1};
    return counter.fetch_add(1, std::memory_order_relaxed);
}

[[nodiscard]] fs::path normalize_existing_or_lexical(const fs::path& path)
{
    std::error_code error;
    const auto canonical = fs::weakly_canonical(path, error);
    return error ? path.lexically_normal() : canonical;
}

[[nodiscard]] bool safe_cache_hierarchy(const fs::path& cache_root, const fs::path& parent) noexcept
{
    for (const auto& candidate :
         {cache_root / ".noveltea", cache_root / ".noveltea/build", parent}) {
        std::error_code error;
        const auto status = fs::symlink_status(candidate, error);
        if (!error && fs::is_symlink(status))
            return false;
    }
    return true;
}

[[nodiscard]] fs::path user_config_root()
{
#if defined(_WIN32)
    if (const auto* override = _wgetenv(L"NOVELTEA_USER_CONFIG_ROOT"); override && *override)
        return fs::path(override);
    if (const auto* home = _wgetenv(L"USERPROFILE"); home && *home)
        return fs::path(home) / ".noveltea";
#else
    if (const char* override = std::getenv("NOVELTEA_USER_CONFIG_ROOT"); override && *override)
        return runtime_path_from_utf8(override);
    if (const char* home = std::getenv("HOME"); home && *home)
        return runtime_path_from_utf8(home) / ".noveltea";
#endif
    return fs::current_path() / ".noveltea";
}

[[nodiscard]] std::optional<std::string> read_bounded_text(const fs::path& path,
                                                           std::uintmax_t limit)
{
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (error || fs::is_symlink(status) || !fs::is_regular_file(status))
        return std::nullopt;
    const auto size = fs::file_size(path, error);
    if (error || size > limit)
        return std::nullopt;
    std::ifstream input(path, std::ios::binary);
    if (!input)
        return std::nullopt;
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (size > 0 && (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
                     input.peek() != std::char_traits<char>::eof() || input.bad()))
        return std::nullopt;
    return bytes;
}

[[nodiscard]] std::uint64_t clamp_user_budget_bytes(std::uint64_t value) noexcept
{
    return std::clamp(value, kMinPreparedMediaCacheBudgetBytes, kMaxPreparedMediaCacheBudgetBytes);
}

// Non-blocking OS advisory file lock used for cross-process leases, active
// staging directories, and safe eviction synchronization.
class NonBlockingFileLock {
public:
    NonBlockingFileLock() = default;
    NonBlockingFileLock(const NonBlockingFileLock&) = delete;
    NonBlockingFileLock& operator=(const NonBlockingFileLock&) = delete;
    NonBlockingFileLock(NonBlockingFileLock&& other) noexcept { *this = std::move(other); }
    NonBlockingFileLock& operator=(NonBlockingFileLock&& other) noexcept
    {
        if (this == &other)
            return *this;
        release();
#if defined(_WIN32)
        handle_ = other.handle_;
        overlapped_ = other.overlapped_;
        acquired_ = other.acquired_;
        other.handle_ = INVALID_HANDLE_VALUE;
        other.acquired_ = false;
#else
        descriptor_ = other.descriptor_;
        acquired_ = other.acquired_;
        other.descriptor_ = -1;
        other.acquired_ = false;
#endif
        return *this;
    }

    ~NonBlockingFileLock() { release(); }

    enum class Result {
        Acquired,
        Busy,
        Unavailable
    };

    [[nodiscard]] Result try_acquire(const fs::path& path, bool create) noexcept
    {
        release();
#if defined(_WIN32)
        const DWORD disposition = create ? OPEN_ALWAYS : OPEN_EXISTING;
        handle_ =
            CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        disposition, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE)
            return Result::Unavailable;
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(handle_, &info) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
            GetFileType(handle_) != FILE_TYPE_DISK) {
            release();
            return Result::Unavailable;
        }
        overlapped_ = OVERLAPPED{};
        if (LockFileEx(handle_, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0,
                       &overlapped_) != 0) {
            acquired_ = true;
            return Result::Acquired;
        }
        const DWORD err = GetLastError();
        release();
        return err == ERROR_LOCK_VIOLATION ? Result::Busy : Result::Unavailable;
#else
        const int flags = O_RDWR | O_CLOEXEC | O_NOFOLLOW | (create ? O_CREAT : 0);
        descriptor_ = ::open(path.c_str(), flags, 0600);
        if (descriptor_ < 0)
            return Result::Unavailable;
        struct stat status {};
        if (::fstat(descriptor_, &status) != 0 || !S_ISREG(status.st_mode)) {
            release();
            return Result::Unavailable;
        }
        for (;;) {
            if (::flock(descriptor_, LOCK_EX | LOCK_NB) == 0) {
                acquired_ = true;
                return Result::Acquired;
            }
            if (errno == EINTR)
                continue;
            const int err = errno;
            release();
            return (err == EWOULDBLOCK || err == EAGAIN) ? Result::Busy : Result::Unavailable;
        }
#endif
    }

    [[nodiscard]] bool acquired() const noexcept { return acquired_; }

    void release() noexcept
    {
#if defined(_WIN32)
        if (handle_ != INVALID_HANDLE_VALUE) {
            if (acquired_)
                UnlockFileEx(handle_, 0, 1, 0, &overlapped_);
            CloseHandle(handle_);
            handle_ = INVALID_HANDLE_VALUE;
            acquired_ = false;
        }
#else
        if (descriptor_ >= 0) {
            if (acquired_)
                (void)::flock(descriptor_, LOCK_UN);
            ::close(descriptor_);
            descriptor_ = -1;
            acquired_ = false;
        }
#endif
    }

private:
#if defined(_WIN32)
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    OVERLAPPED overlapped_{};
    bool acquired_ = false;
#else
    int descriptor_ = -1;
    bool acquired_ = false;
#endif
};

struct ProcessCacheRegistry {
    std::mutex mutex;
    // Keyed by (canonical_parent_utf8, content_hash) -> active lease count
    std::map<std::pair<std::string, std::string>, std::size_t> active_leases;
    // Keyed by (canonical_parent_utf8, content_hash) -> active in-flight write count
    std::map<std::pair<std::string, std::string>, std::size_t> in_flight_keys;
    // Active staging directories (canonical/normalized path utf8) -> ref count
    std::map<std::string, std::size_t> in_flight_staging_dirs;
};

ProcessCacheRegistry& cache_registry()
{
    static ProcessCacheRegistry registry;
    return registry;
}

[[nodiscard]] std::string path_key(const fs::path& path)
{
    return runtime_path_to_utf8(normalize_existing_or_lexical(path));
}

[[nodiscard]] bool has_in_process_lease(const std::string& parent_key, const std::string& key)
{
    auto& reg = cache_registry();
    std::lock_guard lock(reg.mutex);
    const auto it = reg.active_leases.find({parent_key, key});
    return it != reg.active_leases.end() && it->second > 0;
}

[[nodiscard]] bool has_in_process_in_flight_key(const std::string& parent_key,
                                                const std::string& key)
{
    auto& reg = cache_registry();
    std::lock_guard lock(reg.mutex);
    const auto it = reg.in_flight_keys.find({parent_key, key});
    return it != reg.in_flight_keys.end() && it->second > 0;
}

[[nodiscard]] bool has_in_process_staging_dir(const fs::path& stage_dir)
{
    const auto key = path_key(stage_dir);
    auto& reg = cache_registry();
    std::lock_guard lock(reg.mutex);
    const auto it = reg.in_flight_staging_dirs.find(key);
    return it != reg.in_flight_staging_dirs.end() && it->second > 0;
}

// Probe cross-process lease files under <parent>/.leases/<key>.*.lease.
// Dead-process stale lease files (lockable immediately) are cleaned up safely.
[[nodiscard]] bool has_cross_process_lease(const fs::path& parent, const std::string& key)
{
    const auto leases_dir = parent / ".leases";
    std::error_code error;
    const auto status = fs::symlink_status(leases_dir, error);
    if (error || fs::is_symlink(status) || !fs::is_directory(status))
        return false;
    const std::string prefix = key + ".";
    for (const auto& entry : fs::directory_iterator(leases_dir, error)) {
        if (error)
            break;
        const auto name = runtime_path_to_utf8(entry.path().filename());
        if (!name.starts_with(prefix) || !name.ends_with(".lease"))
            continue;
        NonBlockingFileLock probe;
        const auto res = probe.try_acquire(entry.path(), false);
        if (res == NonBlockingFileLock::Result::Busy)
            return true;
        if (res == NonBlockingFileLock::Result::Acquired) {
            // Holder is dead; reclaim the stale lease marker safely.
            std::error_code rm_error;
            fs::remove(entry.path(), rm_error);
            probe.release();
        }
    }
    return false;
}

[[nodiscard]] bool is_key_leased(const fs::path& parent, const std::string& parent_key,
                                 const std::string& key,
                                 const std::set<std::string>& extra_protected_keys)
{
    if (extra_protected_keys.contains(key))
        return true;
    if (has_in_process_lease(parent_key, key))
        return true;
    return has_cross_process_lease(parent, key);
}

[[nodiscard]] bool is_key_in_flight(const fs::path& parent, const std::string& parent_key,
                                    const std::string& key)
{
    if (has_in_process_in_flight_key(parent_key, key))
        return true;
    const auto lock_file = parent / ".locks" / (key + ".lock");
    std::error_code error;
    if (!fs::exists(fs::symlink_status(lock_file, error)) || error)
        return false;
    NonBlockingFileLock probe;
    return probe.try_acquire(lock_file, false) == NonBlockingFileLock::Result::Busy;
}

[[nodiscard]] bool is_temp_dir_in_flight(const fs::path& dir)
{
    if (has_in_process_staging_dir(dir))
        return true;
    const auto lock_file = dir / ".active.lock";
    std::error_code error;
    if (!fs::exists(fs::symlink_status(lock_file, error)) || error)
        return false;
    NonBlockingFileLock probe;
    return probe.try_acquire(lock_file, false) == NonBlockingFileLock::Result::Busy;
}

[[nodiscard]] std::uint64_t directory_regular_bytes(const fs::path& dir) noexcept
{
    std::uint64_t total = 0;
    std::error_code error;
    const auto status = fs::symlink_status(dir, error);
    if (error || fs::is_symlink(status))
        return 0;
    if (fs::is_regular_file(status)) {
        const auto sz = fs::file_size(dir, error);
        return error ? 0 : static_cast<std::uint64_t>(sz);
    }
    if (!fs::is_directory(status))
        return 0;
    for (const auto& entry : fs::recursive_directory_iterator(
             dir, fs::directory_options::skip_permission_denied, error)) {
        if (error)
            break;
        std::error_code entry_error;
        const auto entry_status = entry.symlink_status(entry_error);
        if (entry_error || fs::is_symlink(entry_status) || !fs::is_regular_file(entry_status))
            continue;
        const auto sz = entry.file_size(entry_error);
        if (!entry_error)
            total += static_cast<std::uint64_t>(sz);
    }
    return total;
}

// Fast structural/version validation for eviction classification without
// hashing 128 MiB media streams. Full SHA-256 verification still runs in
// verified_video_cache() before any entry is consumed.
[[nodiscard]] bool is_current_verified_shape(const fs::path& entry_dir, const std::string& key)
{
    try {
        const auto metadata_path = entry_dir / "focused-cache.json";
        const auto text = read_bounded_text(metadata_path, kMaxCacheMetadataBytes);
        if (!text)
            return false;
        const auto parsed = json_access::parse(*text);
        if (!parsed || !parsed->is_object())
            return false;
        const auto& metadata = *parsed;
        if (metadata.contains("schema") &&
            metadata.at("schema") == "noveltea.private.prepared-media-audio-cache") {
            if (metadata.size() != 9 || !metadata.contains("version") ||
                !metadata.contains("contentHash") || !metadata.contains("representationVersion") ||
                !metadata.contains("toolRelease") || !metadata.contains("hasAudio") ||
                !metadata.contains("audioContentHash") || !metadata.contains("audioSha256") ||
                !metadata.contains("durationMs"))
                return false;
            if (metadata.at("version") != 1 || metadata.at("contentHash") != Json(key) ||
                metadata.at("representationVersion") !=
                    Json(kCurrentPreparedMediaRepresentationVersion) ||
                metadata.at("toolRelease") != Json(kCurrentPreparedMediaToolRelease) ||
                !metadata.at("hasAudio").is_bool())
                return false;
            std::error_code error;
            const auto audio_path = entry_dir / "audio.flac";
            const auto audio_status = fs::symlink_status(audio_path, error);
            if (!metadata.at("hasAudio").as<bool>()) {
                return metadata.at("audioContentHash").is_null() &&
                       metadata.at("audioSha256").is_null() &&
                       metadata.at("durationMs").is_null() && !fs::exists(audio_status) &&
                       (!error || error == std::errc::no_such_file_or_directory);
            }
            if (!metadata.at("audioContentHash").is_string() ||
                !metadata.at("audioSha256").is_string() || !metadata.at("durationMs").is_uint64() ||
                metadata.at("durationMs").as<std::uint64_t>() == 0 || error ||
                fs::is_symlink(audio_status) || !fs::is_regular_file(audio_status))
                return false;
            const auto audio_size = fs::file_size(audio_path, error);
            return !error && audio_size > 0;
        }
        if (metadata.size() != 14 || !metadata.contains("schema") ||
            !metadata.contains("version") || !metadata.contains("contentHash") ||
            !metadata.contains("representationVersion") || !metadata.contains("toolRelease") ||
            !metadata.contains("recipe") || !metadata.at("recipe").is_object() ||
            !metadata.contains("width") || !metadata.contains("height") ||
            !metadata.contains("reducedPrecision") || !metadata.contains("audioIgnored") ||
            !metadata.contains("samples") || !metadata.contains("videoSha256") ||
            !metadata.contains("alphaContentHash") || !metadata.contains("alphaSha256"))
            return false;
        if (metadata.at("schema") != "noveltea.private.prepared-media-cache" ||
            metadata.at("version") != 1 || metadata.at("contentHash") != Json(key) ||
            metadata.at("representationVersion") !=
                Json(kCurrentPreparedMediaRepresentationVersion) ||
            metadata.at("toolRelease") != Json(kCurrentPreparedMediaToolRelease) ||
            !metadata.at("width").is_uint64() || !metadata.at("height").is_uint64() ||
            !metadata.at("reducedPrecision").is_bool() || !metadata.at("audioIgnored").is_bool() ||
            !metadata.at("videoSha256").is_string())
            return false;
        const auto width = metadata.at("width").as<std::uint64_t>();
        const auto height = metadata.at("height").as<std::uint64_t>();
        if (width < 1 || width > 8192 || height < 1 || height > 8192)
            return false;
        const auto& samples = metadata.at("samples");
        if (!samples.is_array() || samples.empty() || samples.size() > 65536)
            return false;
        std::error_code error;
        const auto video_path = entry_dir / "opaque.webm";
        const auto video_status = fs::symlink_status(video_path, error);
        if (error || fs::is_symlink(video_status) || !fs::is_regular_file(video_status))
            return false;
        const auto video_size = fs::file_size(video_path, error);
        if (error || video_size == 0)
            return false;
        const auto alpha_path = entry_dir / "alpha.webp";
        const auto alpha_status = fs::symlink_status(alpha_path, error);
        if (metadata.at("alphaSha256").is_null()) {
            if (!metadata.at("alphaContentHash").is_null() || fs::exists(alpha_status) ||
                (error && error != std::errc::no_such_file_or_directory))
                return false;
        } else {
            if (!metadata.at("alphaContentHash").is_string() ||
                !metadata.at("alphaSha256").is_string() || error || fs::is_symlink(alpha_status) ||
                !fs::is_regular_file(alpha_status))
                return false;
            const auto alpha_size = fs::file_size(alpha_path, error);
            if (error || alpha_size == 0)
                return false;
        }
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

[[nodiscard]] fs::file_time_type entry_access_time(const fs::path& entry_dir) noexcept
{
    std::error_code error;
    const auto meta = entry_dir / "focused-cache.json";
    auto ts = fs::last_write_time(meta, error);
    if (!error)
        return ts;
    ts = fs::last_write_time(entry_dir, error);
    if (!error)
        return ts;
    return fs::file_time_type::min();
}

void write_reclaim_marker(const fs::path& parent, const std::string& key) noexcept
{
    if (!is_hex64(key))
        return;
    try {
        const auto dir = parent / ".reclaim";
        std::error_code error;
        if (fs::is_symlink(fs::symlink_status(dir, error)))
            return;
        fs::create_directories(dir, error);
        if (error)
            return;
        const auto marker = dir / (key + ".reclaim");
        std::ofstream out(marker, std::ios::binary | std::ios::trunc);
        out << "1";
    } catch (...) {
    }
}

void remove_reclaim_marker(const fs::path& parent, const std::string& key) noexcept
{
    if (!is_hex64(key))
        return;
    std::error_code error;
    fs::remove(parent / ".reclaim" / (key + ".reclaim"), error);
}

[[nodiscard]] bool has_reclaim_marker(const fs::path& parent, const std::string& key) noexcept
{
    if (!is_hex64(key))
        return false;
    std::error_code error;
    const auto status = fs::symlink_status(parent / ".reclaim" / (key + ".reclaim"), error);
    return !error && !fs::is_symlink(status) && fs::is_regular_file(status);
}

enum class CandidateKind {
    ContentEntry,
    TempDirectory
};

struct CacheCandidate {
    CandidateKind kind = CandidateKind::ContentEntry;
    std::string key;
    fs::path path;
    std::uint64_t bytes = 0;
    // Eviction priority tier:
    //   0 = orphaned temp dir, damaged/corrupt entry, or obsolete representation/tool
    //   1 = verified current entry not in referenced_keys
    //   2 = verified current entry in referenced_keys (or unpartitioned)
    int tier = 2;
    fs::file_time_type access_time = fs::file_time_type::min();
    bool leased = false;
    bool in_flight = false;
};

[[nodiscard]] std::vector<CacheCandidate>
scan_cache_candidates(const fs::path& cache_root, const fs::path& parent,
                      const std::set<std::string>& referenced_keys,
                      const std::set<std::string>& extra_protected_keys)
{
    std::vector<CacheCandidate> entries;
    if (!safe_cache_hierarchy(cache_root, parent))
        return entries;
    std::error_code error;
    if (!fs::is_directory(parent, error) || error)
        return entries;
    const auto parent_key = path_key(parent);
    for (const auto& item : fs::directory_iterator(parent, error)) {
        if (error)
            break;
        std::error_code item_error;
        const auto status = item.symlink_status(item_error);
        if (item_error || fs::is_symlink(status))
            continue;
        const auto name = runtime_path_to_utf8(item.path().filename());
        if (name == ".locks" || name == ".leases" || name == ".reclaim")
            continue;
        if (name.starts_with(".partial-") || name.starts_with(".damaged-") ||
            name.starts_with(".focused-") || name.starts_with(".evicting-")) {
            CacheCandidate candidate;
            candidate.kind = CandidateKind::TempDirectory;
            candidate.key = name;
            candidate.path = item.path();
            candidate.bytes = directory_regular_bytes(item.path());
            candidate.tier = 0;
            candidate.access_time = entry_access_time(item.path());
            candidate.in_flight = is_temp_dir_in_flight(item.path());
            entries.push_back(std::move(candidate));
            continue;
        }
        if (!is_hex64(name) || !fs::is_directory(status))
            continue;
        CacheCandidate candidate;
        candidate.kind = CandidateKind::ContentEntry;
        candidate.key = name;
        candidate.path = item.path();
        candidate.bytes = directory_regular_bytes(item.path());
        candidate.access_time = entry_access_time(item.path());
        candidate.leased = is_key_leased(parent, parent_key, name, extra_protected_keys);
        candidate.in_flight = is_key_in_flight(parent, parent_key, name);
        const bool current = is_current_verified_shape(item.path(), name);
        if (!current)
            candidate.tier = 0;
        else if (!referenced_keys.empty() && !referenced_keys.contains(name))
            candidate.tier = 1;
        else
            candidate.tier = 2;
        entries.push_back(std::move(candidate));
    }
    return entries;
}

// Safely remove a cache entry under its per-key lock after re-verifying no
// lease or concurrent writer arrived in the meantime.
enum class RemoveOutcome {
    Removed,
    ProtectedLeased,
    ProtectedInFlight,
    Failed
};

[[nodiscard]] RemoveOutcome try_remove_candidate(const fs::path& parent,
                                                 const std::string& parent_key,
                                                 const CacheCandidate& candidate,
                                                 const std::set<std::string>& extra_protected_keys)
{
    if (candidate.kind == CandidateKind::TempDirectory) {
        if (is_temp_dir_in_flight(candidate.path))
            return RemoveOutcome::ProtectedInFlight;
        std::error_code rm_error;
        fs::remove_all(candidate.path, rm_error);
        return rm_error ? RemoveOutcome::Failed : RemoveOutcome::Removed;
    }

    if (has_in_process_in_flight_key(parent_key, candidate.key))
        return RemoveOutcome::ProtectedInFlight;
    const auto locks_dir = parent / ".locks";
    std::error_code dir_error;
    if (fs::is_symlink(fs::symlink_status(locks_dir, dir_error)))
        return RemoveOutcome::Failed;
    fs::create_directories(locks_dir, dir_error);
    NonBlockingFileLock key_lock;
    const auto lock_res = key_lock.try_acquire(locks_dir / (candidate.key + ".lock"), true);
    if (lock_res == NonBlockingFileLock::Result::Busy)
        return RemoveOutcome::ProtectedInFlight;
    if (lock_res != NonBlockingFileLock::Result::Acquired)
        return RemoveOutcome::Failed;

    // Re-check leases while holding the exclusive per-key lock.
    if (is_key_leased(parent, parent_key, candidate.key, extra_protected_keys))
        return RemoveOutcome::ProtectedLeased;

    std::error_code rm_error;
    fs::remove_all(candidate.path, rm_error);
    if (rm_error)
        return RemoveOutcome::Failed;
    remove_reclaim_marker(parent, candidate.key);
    return RemoveOutcome::Removed;
}

void finalize_stats(PreparedMediaCacheStats& stats, std::uint64_t budget_bytes) noexcept
{
    stats.budget_bytes = budget_bytes;
    stats.retained_bytes =
        stats.total_bytes >= stats.freed_bytes ? stats.total_bytes - stats.freed_bytes : 0;
    stats.retained_entries = stats.total_entries >= stats.evicted_entries
                                 ? stats.total_entries - stats.evicted_entries
                                 : 0;
    if (stats.retained_bytes > budget_bytes) {
        stats.overshoot = true;
        stats.overshoot_bytes = stats.retained_bytes - budget_bytes;
    } else {
        stats.overshoot = false;
        stats.overshoot_bytes = 0;
    }
}

} // namespace

struct PreparedMediaLease::Impl {
    fs::path cache_root;
    fs::path parent;
    std::string parent_key;
    std::string content_hash;
    fs::path lease_file;
    NonBlockingFileLock lock;
    std::optional<std::uint64_t> budget_bytes;
    bool active = false;

    void release() noexcept
    {
        if (!active)
            return;
        active = false;
        bool last_in_process = false;
        {
            auto& reg = cache_registry();
            std::lock_guard guard(reg.mutex);
            const auto it = reg.active_leases.find({parent_key, content_hash});
            if (it != reg.active_leases.end()) {
                if (it->second <= 1) {
                    reg.active_leases.erase(it);
                    last_in_process = true;
                } else {
                    --it->second;
                }
            }
        }
        if (!lease_file.empty()) {
            std::error_code rm_error;
            fs::remove(lease_file, rm_error);
        }
        lock.release();

        // Release unused storage safely once work ends: honor deferred Clear
        // Cache reclamation first, then enforce the cache budget if overshot.
        if (last_in_process && !cache_root.empty()) {
            try {
                (void)reclaim_deferred_prepared_media_cache(cache_root, {}, budget_bytes);
            } catch (...) {
            }
        }
    }

    ~Impl() { release(); }
};

PreparedMediaLease::PreparedMediaLease() noexcept = default;
PreparedMediaLease::PreparedMediaLease(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
PreparedMediaLease::~PreparedMediaLease() = default;
PreparedMediaLease::PreparedMediaLease(PreparedMediaLease&& other) noexcept = default;
PreparedMediaLease& PreparedMediaLease::operator=(PreparedMediaLease&& other) noexcept = default;

bool PreparedMediaLease::active() const noexcept { return impl_ && impl_->active; }

const std::string& PreparedMediaLease::content_hash() const noexcept
{
    static const std::string empty;
    return impl_ ? impl_->content_hash : empty;
}

void PreparedMediaLease::release() noexcept
{
    if (impl_)
        impl_->release();
}

struct PreparedMediaInFlightGuard::Impl {
    std::string parent_key;
    std::string content_hash;
    std::string staging_key;
    fs::path active_lock_file;
    NonBlockingFileLock staging_lock;
    bool active = false;

    void release() noexcept
    {
        if (!active)
            return;
        active = false;
        {
            auto& reg = cache_registry();
            std::lock_guard guard(reg.mutex);
            if (!content_hash.empty()) {
                const auto it = reg.in_flight_keys.find({parent_key, content_hash});
                if (it != reg.in_flight_keys.end()) {
                    if (it->second <= 1)
                        reg.in_flight_keys.erase(it);
                    else
                        --it->second;
                }
            }
            if (!staging_key.empty()) {
                const auto it = reg.in_flight_staging_dirs.find(staging_key);
                if (it != reg.in_flight_staging_dirs.end()) {
                    if (it->second <= 1)
                        reg.in_flight_staging_dirs.erase(it);
                    else
                        --it->second;
                }
            }
        }
        if (!active_lock_file.empty()) {
            std::error_code rm_error;
            fs::remove(active_lock_file, rm_error);
        }
        staging_lock.release();
    }

    ~Impl() { release(); }
};

PreparedMediaInFlightGuard::PreparedMediaInFlightGuard() noexcept = default;
PreparedMediaInFlightGuard::PreparedMediaInFlightGuard(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl))
{
}
PreparedMediaInFlightGuard::~PreparedMediaInFlightGuard() = default;
PreparedMediaInFlightGuard::PreparedMediaInFlightGuard(
    PreparedMediaInFlightGuard&& other) noexcept = default;
PreparedMediaInFlightGuard&
PreparedMediaInFlightGuard::operator=(PreparedMediaInFlightGuard&& other) noexcept = default;

void PreparedMediaInFlightGuard::release() noexcept
{
    if (impl_)
        impl_->release();
}

std::filesystem::path prepared_media_cache_dir(const std::filesystem::path& cache_root)
{
    return cache_root / ".noveltea/build/prepared-media";
}

static Json user_preferences_object()
{
    try {
        const auto config_text =
            read_bounded_text(user_config_root() / "config.json", kMaxUserConfigBytes);
        if (!config_text)
            return Json::object();
        const auto parsed = json_access::parse(*config_text);
        if (!parsed || !parsed->is_object())
            return Json::object();
        if (!parsed->contains("format") || !parsed->contains("formatVersion") ||
            parsed->at("format") != "noveltea.user-config" || parsed->at("formatVersion") != 1)
            return Json::object();
        const auto* preferences = json_access::member(*parsed, "preferences");
        if (!preferences || !preferences->is_object())
            return Json::object();
        return *preferences;
    } catch (...) {
        return Json::object();
    }
}

static Json video_preferences()
{
    const auto preferences = user_preferences_object();
    const auto* video_cache = json_access::member(preferences, "videoCache");
    if (!video_cache || !valid_video_preferences(*video_cache))
        return Json::object();
    return *video_cache;
}

unsigned resolve_working_video_height()
{
    const auto preferences = video_preferences();
    const auto* height = json_access::member(preferences, "workingHeight");
    return height ? height->as<unsigned>() : 720;
}

unsigned resolve_background_ffmpeg_threads()
{
    const auto preferences = user_preferences_object();
    const auto* bg = json_access::member(preferences, "backgroundProcessing");
    if (!bg || !valid_background_processing_preferences(*bg))
        return 2;
    const auto preset = bg->at("resourcePreset").as<std::string>();
    if (preset == "low")
        return 1;
    if (preset == "maximum")
        return 4;
    return 2;
}

std::uint64_t resolve_prepared_media_cache_budget_bytes()
{
    if (const char* env_override = std::getenv("NOVELTEA_PREPARED_MEDIA_CACHE_MAX_BYTES");
        env_override && *env_override) {
        char* end = nullptr;
        errno = 0;
        const auto parsed = std::strtoull(env_override, &end, 10);
        if (errno == 0 && end && *end == '\0' && parsed > 0)
            return static_cast<std::uint64_t>(parsed);
    }
    const auto preferences = video_preferences();
    const auto* max_bytes = json_access::member(preferences, "maxBytes");
    if (max_bytes && max_bytes->is_uint64())
        return clamp_user_budget_bytes(max_bytes->as<std::uint64_t>());
    return kDefaultPreparedMediaCacheBudgetBytes;
}

PreparedMediaLease acquire_prepared_media_lease(const std::filesystem::path& cache_root,
                                                const std::string& content_hash,
                                                std::optional<std::uint64_t> budget_bytes)
{
    if (cache_root.empty() || !is_hex64(content_hash))
        return {};
    const auto parent = prepared_media_cache_dir(cache_root);
    if (!safe_cache_hierarchy(cache_root, parent))
        return {};
    auto impl = std::make_unique<PreparedMediaLease::Impl>();
    impl->cache_root = cache_root;
    impl->parent = parent;
    impl->parent_key = path_key(parent);
    impl->content_hash = content_hash;
    impl->budget_bytes = budget_bytes;
    {
        auto& reg = cache_registry();
        std::lock_guard guard(reg.mutex);
        ++reg.active_leases[{impl->parent_key, content_hash}];
    }
    impl->active = true;
    try {
        const auto leases_dir = parent / ".leases";
        std::error_code dir_error;
        if (!fs::is_symlink(fs::symlink_status(leases_dir, dir_error))) {
            fs::create_directories(leases_dir, dir_error);
            if (!dir_error) {
                const auto file = leases_dir / (content_hash + "." + std::to_string(current_pid()) +
                                                "-" + std::to_string(next_token_id()) + ".lease");
                if (impl->lock.try_acquire(file, true) == NonBlockingFileLock::Result::Acquired)
                    impl->lease_file = file;
            }
        }
    } catch (...) {
        // In-process lease protection remains active even if the cache directory
        // is not yet writable.
    }
    return PreparedMediaLease(std::move(impl));
}

PreparedMediaInFlightGuard
register_prepared_media_in_flight(const std::filesystem::path& cache_root,
                                  const std::string& content_hash,
                                  const std::filesystem::path& staging_dir)
{
    auto impl = std::make_unique<PreparedMediaInFlightGuard::Impl>();
    const auto parent = prepared_media_cache_dir(cache_root);
    impl->parent_key = path_key(parent);
    impl->content_hash = content_hash;
    if (!staging_dir.empty())
        impl->staging_key = path_key(staging_dir);
    {
        auto& reg = cache_registry();
        std::lock_guard guard(reg.mutex);
        if (!impl->content_hash.empty())
            ++reg.in_flight_keys[{impl->parent_key, impl->content_hash}];
        if (!impl->staging_key.empty())
            ++reg.in_flight_staging_dirs[impl->staging_key];
    }
    impl->active = true;
    if (!staging_dir.empty()) {
        try {
            std::error_code error;
            if (fs::is_directory(staging_dir, error) && !error) {
                const auto lock_path = staging_dir / ".active.lock";
                if (impl->staging_lock.try_acquire(lock_path, true) ==
                    NonBlockingFileLock::Result::Acquired)
                    impl->active_lock_file = lock_path;
            }
        } catch (...) {
        }
    }
    return PreparedMediaInFlightGuard(std::move(impl));
}

void touch_prepared_media_entry(const std::filesystem::path& entry_dir) noexcept
{
    std::error_code error;
    const auto meta = entry_dir / "focused-cache.json";
    const auto now = fs::file_time_type::clock::now();
    fs::last_write_time(meta, now, error);
}

void clear_prepared_media_reclaim_marker(const std::filesystem::path& cache_root,
                                         const std::string& content_hash) noexcept
{
    if (cache_root.empty() || !is_hex64(content_hash))
        return;
    remove_reclaim_marker(prepared_media_cache_dir(cache_root), content_hash);
}

PreparedMediaCacheStats
inspect_prepared_media_cache(const std::filesystem::path& cache_root,
                             std::optional<std::uint64_t> budget_bytes,
                             const std::set<std::string>& extra_protected_keys)
{
    const auto effective_budget =
        budget_bytes.value_or(resolve_prepared_media_cache_budget_bytes());
    PreparedMediaCacheStats stats;
    stats.budget_bytes = effective_budget;
    if (cache_root.empty())
        return stats;
    const auto parent = prepared_media_cache_dir(cache_root);
    const auto entries = scan_cache_candidates(cache_root, parent, {}, extra_protected_keys);
    for (const auto& entry : entries) {
        stats.total_bytes += entry.bytes;
        ++stats.total_entries;
        if (entry.tier < 2)
            stats.obsolete_bytes += entry.bytes;
        if (entry.leased) {
            stats.leased_bytes += entry.bytes;
            ++stats.protected_leased_entries;
        } else if (entry.in_flight) {
            stats.in_flight_bytes += entry.bytes;
            ++stats.protected_in_flight_entries;
        }
        if (entry.kind == CandidateKind::ContentEntry && has_reclaim_marker(parent, entry.key))
            ++stats.deferred_reclaim_entries;
    }
    finalize_stats(stats, effective_budget);
    return stats;
}

PreparedMediaCacheStats enforce_prepared_media_cache_budget(
    const std::filesystem::path& cache_root, std::optional<std::uint64_t> budget_bytes,
    const std::set<std::string>& referenced_keys, const std::set<std::string>& extra_protected_keys)
{
    const auto effective_budget =
        budget_bytes.value_or(resolve_prepared_media_cache_budget_bytes());
    PreparedMediaCacheStats stats;
    stats.budget_bytes = effective_budget;
    if (cache_root.empty())
        return stats;
    const auto parent = prepared_media_cache_dir(cache_root);
    const auto parent_key = path_key(parent);
    auto entries = scan_cache_candidates(cache_root, parent, referenced_keys, extra_protected_keys);

    std::vector<std::size_t> evictable;
    evictable.reserve(entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& entry = entries[i];
        stats.total_bytes += entry.bytes;
        ++stats.total_entries;
        if (entry.tier < 2)
            stats.obsolete_bytes += entry.bytes;
        if (entry.leased) {
            stats.leased_bytes += entry.bytes;
            ++stats.protected_leased_entries;
        } else if (entry.in_flight) {
            stats.in_flight_bytes += entry.bytes;
            ++stats.protected_in_flight_entries;
        } else {
            evictable.push_back(i);
        }
    }

    if (stats.total_bytes > effective_budget) {
        std::sort(evictable.begin(), evictable.end(), [&](std::size_t a, std::size_t b) {
            const auto& left = entries[a];
            const auto& right = entries[b];
            if (left.tier != right.tier)
                return left.tier < right.tier;
            if (left.access_time != right.access_time)
                return left.access_time < right.access_time;
            return left.key < right.key;
        });

        std::uint64_t remaining = stats.total_bytes;
        for (const auto index : evictable) {
            if (remaining <= effective_budget)
                break;
            const auto& candidate = entries[index];
            const auto outcome =
                try_remove_candidate(parent, parent_key, candidate, extra_protected_keys);
            if (outcome == RemoveOutcome::Removed) {
                remaining = remaining >= candidate.bytes ? remaining - candidate.bytes : 0;
                stats.freed_bytes += candidate.bytes;
                ++stats.evicted_entries;
                if (candidate.tier < 2)
                    ++stats.evicted_obsolete_entries;
            } else if (outcome == RemoveOutcome::ProtectedLeased) {
                stats.leased_bytes += candidate.bytes;
                ++stats.protected_leased_entries;
            } else if (outcome == RemoveOutcome::ProtectedInFlight) {
                stats.in_flight_bytes += candidate.bytes;
                ++stats.protected_in_flight_entries;
            }
        }
    }

    for (const auto& entry : entries) {
        if (entry.kind == CandidateKind::ContentEntry && fs::exists(entry.path) &&
            has_reclaim_marker(parent, entry.key))
            ++stats.deferred_reclaim_entries;
    }
    finalize_stats(stats, effective_budget);
    return stats;
}

PreparedMediaCacheStats
clear_prepared_media_cache(const std::filesystem::path& cache_root,
                           const std::set<std::string>& extra_protected_keys,
                           std::optional<std::uint64_t> budget_bytes)
{
    const auto effective_budget =
        budget_bytes.value_or(resolve_prepared_media_cache_budget_bytes());
    PreparedMediaCacheStats stats;
    stats.budget_bytes = effective_budget;
    if (cache_root.empty())
        return stats;
    const auto parent = prepared_media_cache_dir(cache_root);
    const auto parent_key = path_key(parent);
    auto entries = scan_cache_candidates(cache_root, parent, {}, extra_protected_keys);

    // Order obsolete entries first so even partial failures leave the cleanest state.
    std::sort(entries.begin(), entries.end(), [](const CacheCandidate& a, const CacheCandidate& b) {
        if (a.tier != b.tier)
            return a.tier < b.tier;
        if (a.access_time != b.access_time)
            return a.access_time < b.access_time;
        return a.key < b.key;
    });

    for (const auto& entry : entries) {
        stats.total_bytes += entry.bytes;
        ++stats.total_entries;
        if (entry.tier < 2)
            stats.obsolete_bytes += entry.bytes;
        if (entry.leased) {
            stats.leased_bytes += entry.bytes;
            ++stats.protected_leased_entries;
            if (entry.kind == CandidateKind::ContentEntry) {
                write_reclaim_marker(parent, entry.key);
                ++stats.deferred_reclaim_entries;
            }
            continue;
        }
        if (entry.in_flight) {
            stats.in_flight_bytes += entry.bytes;
            ++stats.protected_in_flight_entries;
            if (entry.kind == CandidateKind::ContentEntry) {
                write_reclaim_marker(parent, entry.key);
                ++stats.deferred_reclaim_entries;
            }
            continue;
        }
        const auto outcome = try_remove_candidate(parent, parent_key, entry, extra_protected_keys);
        if (outcome == RemoveOutcome::Removed) {
            stats.freed_bytes += entry.bytes;
            ++stats.evicted_entries;
            if (entry.tier < 2)
                ++stats.evicted_obsolete_entries;
        } else if (outcome == RemoveOutcome::ProtectedLeased) {
            stats.leased_bytes += entry.bytes;
            ++stats.protected_leased_entries;
            if (entry.kind == CandidateKind::ContentEntry) {
                write_reclaim_marker(parent, entry.key);
                ++stats.deferred_reclaim_entries;
            }
        } else if (outcome == RemoveOutcome::ProtectedInFlight) {
            stats.in_flight_bytes += entry.bytes;
            ++stats.protected_in_flight_entries;
            if (entry.kind == CandidateKind::ContentEntry) {
                write_reclaim_marker(parent, entry.key);
                ++stats.deferred_reclaim_entries;
            }
        }
    }

    // Also mark any in-flight keys whose destination directory does not yet exist
    // so that when their encode completes and active consumption ends, they are
    // reclaimed safely.
    {
        auto& reg = cache_registry();
        std::lock_guard guard(reg.mutex);
        for (const auto& [pair, count] : reg.in_flight_keys) {
            if (count > 0 && pair.first == parent_key && !fs::exists(parent / pair.second)) {
                write_reclaim_marker(parent, pair.second);
                ++stats.deferred_reclaim_entries;
            }
        }
    }

    finalize_stats(stats, effective_budget);
    return stats;
}

PreparedMediaCacheStats
reclaim_deferred_prepared_media_cache(const std::filesystem::path& cache_root,
                                      const std::set<std::string>& extra_protected_keys,
                                      std::optional<std::uint64_t> budget_bytes)
{
    const auto effective_budget =
        budget_bytes.value_or(resolve_prepared_media_cache_budget_bytes());
    if (cache_root.empty())
        return PreparedMediaCacheStats{.budget_bytes = effective_budget};
    const auto parent = prepared_media_cache_dir(cache_root);
    const auto parent_key = path_key(parent);
    std::uint64_t reclaimed_bytes = 0;
    std::size_t reclaimed_entries = 0;

    const auto reclaim_dir = parent / ".reclaim";
    std::error_code dir_error;
    if (safe_cache_hierarchy(cache_root, parent) &&
        !fs::is_symlink(fs::symlink_status(reclaim_dir, dir_error)) &&
        fs::is_directory(reclaim_dir, dir_error)) {
        std::vector<std::string> keys;
        for (const auto& item : fs::directory_iterator(reclaim_dir, dir_error)) {
            if (dir_error)
                break;
            const auto name = runtime_path_to_utf8(item.path().filename());
            if (!name.ends_with(".reclaim"))
                continue;
            const auto key = name.substr(0, name.size() - 8);
            if (is_hex64(key))
                keys.push_back(key);
        }
        for (const auto& key : keys) {
            const auto target = parent / key;
            std::error_code exists_error;
            if (!fs::exists(fs::symlink_status(target, exists_error))) {
                // Only remove the marker if no encode is currently in flight for this key.
                if (!is_key_in_flight(parent, parent_key, key))
                    remove_reclaim_marker(parent, key);
                continue;
            }
            if (is_key_leased(parent, parent_key, key, extra_protected_keys) ||
                is_key_in_flight(parent, parent_key, key))
                continue;
            CacheCandidate candidate;
            candidate.kind = CandidateKind::ContentEntry;
            candidate.key = key;
            candidate.path = target;
            candidate.bytes = directory_regular_bytes(target);
            candidate.tier = 1;
            if (try_remove_candidate(parent, parent_key, candidate, extra_protected_keys) ==
                RemoveOutcome::Removed) {
                reclaimed_bytes += candidate.bytes;
                ++reclaimed_entries;
            }
        }
    }

    auto stats =
        enforce_prepared_media_cache_budget(cache_root, effective_budget, {}, extra_protected_keys);
    stats.total_bytes += reclaimed_bytes;
    stats.freed_bytes += reclaimed_bytes;
    stats.total_entries += reclaimed_entries;
    stats.evicted_entries += reclaimed_entries;
    finalize_stats(stats, effective_budget);
    return stats;
}

Json prepared_media_cache_stats_to_json(const PreparedMediaCacheStats& stats)
{
    return Json::object({{"budgetBytes", stats.budget_bytes},
                         {"totalBytes", stats.total_bytes},
                         {"retainedBytes", stats.retained_bytes},
                         {"freedBytes", stats.freed_bytes},
                         {"leasedBytes", stats.leased_bytes},
                         {"inFlightBytes", stats.in_flight_bytes},
                         {"obsoleteBytes", stats.obsolete_bytes},
                         {"overshootBytes", stats.overshoot_bytes},
                         {"overshoot", stats.overshoot},
                         {"totalEntries", stats.total_entries},
                         {"retainedEntries", stats.retained_entries},
                         {"evictedEntries", stats.evicted_entries},
                         {"evictedObsoleteEntries", stats.evicted_obsolete_entries},
                         {"protectedLeasedEntries", stats.protected_leased_entries},
                         {"protectedInFlightEntries", stats.protected_in_flight_entries},
                         {"deferredReclaimEntries", stats.deferred_reclaim_entries}});
}

Json handle_editor_prepared_media_cache_operation(std::string_view operation,
                                                  std::string_view request_text)
{
    try {
        const auto parsed = json_access::parse(request_text);
        if (!parsed || !parsed->is_object())
            return Json::object(
                {{"ok", false}, {"error", "Invalid prepared-media cache request payload."}});
        const auto& request = *parsed;
        const auto* project_root_value = json_access::member(request, "projectRoot");
        if (!project_root_value || !project_root_value->is_string())
            return Json::object(
                {{"ok", false}, {"error", "Prepared-media cache request requires projectRoot."}});
        const auto project_root = runtime_path_from_utf8(project_root_value->as<std::string>());
        if (!project_root.is_absolute() || !fs::is_directory(project_root))
            return Json::object(
                {{"ok", false}, {"error", "Prepared-media cache projectRoot does not exist."}});

        std::optional<std::uint64_t> budget_bytes;
        if (const auto* budget = json_access::member(request, "budgetBytes");
            budget && !budget->is_null()) {
            if (!budget->is_uint64() || budget->as<std::uint64_t>() == 0)
                return Json::object(
                    {{"ok", false},
                     {"error", "Prepared-media cache budgetBytes must be positive."}});
            budget_bytes = budget->as<std::uint64_t>();
        }

        std::set<std::string> protected_keys;
        if (const auto* keys = json_access::member(request, "protectedKeys");
            keys && !keys->is_null()) {
            if (!keys->is_array())
                return Json::object(
                    {{"ok", false},
                     {"error", "Prepared-media cache protectedKeys must be an array."}});
            for (const auto& item : keys->array_range()) {
                if (!item.is_string() || !is_hex64(item.as<std::string>()))
                    return Json::object(
                        {{"ok", false}, {"error", "Invalid prepared-media protected key."}});
                protected_keys.insert(item.as<std::string>());
            }
        }

        PreparedMediaCacheStats stats;
        if (operation == "inspect-prepared-media-cache")
            stats = inspect_prepared_media_cache(project_root, budget_bytes, protected_keys);
        else if (operation == "clear-prepared-media-cache")
            stats = clear_prepared_media_cache(project_root, protected_keys, budget_bytes);
        else if (operation == "prune-prepared-media-cache")
            stats =
                enforce_prepared_media_cache_budget(project_root, budget_bytes, {}, protected_keys);
        else if (operation == "reclaim-prepared-media-cache")
            stats =
                reclaim_deferred_prepared_media_cache(project_root, protected_keys, budget_bytes);
        else
            return Json::object(
                {{"ok", false}, {"error", "Unknown prepared-media cache operation."}});

        return Json::object({{"ok", true}, {"stats", prepared_media_cache_stats_to_json(stats)}});
    } catch (const std::exception& error) {
        return Json::object({{"ok", false}, {"error", error.what()}});
    }
}

} // namespace noveltea::cli
