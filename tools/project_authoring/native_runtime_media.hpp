#pragma once

#include "native_runtime_media_cache.hpp"

#include <jsoncons/json.hpp>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace noveltea::cli {

enum class MediaFailureKind {
    InvalidContent,
    SourceDrift,
    Infrastructure
};

struct MediaPreparationError : std::runtime_error {
    MediaFailureKind kind;
    explicit MediaPreparationError(const std::string& message,
                                   MediaFailureKind failure = MediaFailureKind::Infrastructure)
        : std::runtime_error(message), kind(failure)
    {
    }
};

[[nodiscard]] jsoncons::json prepare_import_video(const std::filesystem::path& root,
                                                  const std::string& relative,
                                                  const std::string& revision, std::uint64_t budget,
                                                  const std::filesystem::path& cache_root,
                                                  unsigned height);

// The render supervisor owns this unique cache work directory's lifetime,
// including termination before the media compiler can unwind its RAII.
[[nodiscard]] std::filesystem::path
focused_media_work_directory(const std::filesystem::path& cache_root,
                             const std::filesystem::path& private_root);

// Prepare the private runtime representation of semantic video Animation
// motions. Failure is an exception; the caller discards the candidate artifact.
// When cache_root is empty, verified media caches under root. When
// read_cache_root is supplied and differs from cache_root, verified hits may be
// reused read-only from read_cache_root while misses publish only into cache_root.
// When focused_private_root is non-empty, staging occurs inside the supervisor's
// focused media work directory. When out_leases is supplied, active leases for
// every prepared cache entry are transferred to the caller until consumption ends.
void prepare_native_runtime_media(
    jsoncons::json& artifact, const jsoncons::json& project, const jsoncons::json& source_revisions,
    const std::filesystem::path& root, const std::function<bool()>& cancelled,
    const std::filesystem::path& cache_root = {}, const std::filesystem::path& read_cache_root = {},
    const std::filesystem::path& focused_private_root = {},
    std::optional<std::uint64_t> cache_budget_bytes = std::nullopt,
    std::vector<PreparedMediaLease>* out_leases = nullptr, unsigned working_height = 0);

} // namespace noveltea::cli
