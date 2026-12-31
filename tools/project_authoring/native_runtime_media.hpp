#pragma once

#include "native_runtime_media_cache.hpp"

#include <jsoncons/json.hpp>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::cli {

enum class MediaFailureKind {
    InvalidContent,
    SourceDrift,
    Cancelled,
    Timeout,
    DiagnosticOverflow,
    OutputSizeLimit,
    Infrastructure
};

[[nodiscard]] const char* media_failure_kind_name(MediaFailureKind kind) noexcept;

struct MediaPreparationProgress {
    std::string phase;
    std::optional<double> progress;
};

struct MediaPreparationOptions {
    std::function<bool()> cancelled;
    std::function<void(const MediaPreparationProgress&)> on_progress;
    std::vector<std::string> focused_direct_videos;
    std::vector<std::string> focused_audible_videos;
    unsigned ffmpeg_threads = 1;
    std::chrono::milliseconds ffmpeg_timeout = std::chrono::minutes(3);
    std::uint64_t max_diagnostic_bytes = 64ull * 1024 * 1024;
    std::uint64_t max_encoded_output_bytes = 128ull * 1024 * 1024;
    // Editor Play "Wait when needed" mode: include verified cached media and
    // defer unready videos without invoking FFmpeg during Play startup.
    bool cache_only = false;
    // False when the caller explicitly selects opaque or external-mask transparency,
    // so embedded alpha probing and WebP encoding are skipped without changing the
    // picture's content-addressed cache key.
    bool extract_embedded_alpha = true;
};

struct MediaPreparationError : std::runtime_error {
    MediaFailureKind kind;
    explicit MediaPreparationError(const std::string& message,
                                   MediaFailureKind failure = MediaFailureKind::Infrastructure)
        : std::runtime_error(message), kind(failure)
    {
    }
};

// Terminate any active FFmpeg child process groups spawned by this process.
void terminate_active_media_processes() noexcept;

enum class VideoPictureQuality {
    Low,
    Medium,
    High,
    VeryHigh,
    Lossless
};

struct EffectiveVideoPictureRecipe {
    bool working = false;
    VideoPictureQuality quality = VideoPictureQuality::High;
    unsigned max_width = 0;  // 0 means unbounded (source dimensions, capped at decoder limit)
    unsigned max_height = 0; // 0 means unbounded (source dimensions, capped at decoder limit)
};

[[nodiscard]] EffectiveVideoPictureRecipe
resolve_effective_video_picture_recipe(const jsoncons::json& project, const std::string& asset_id,
                                       unsigned working_height = 0,
                                       const jsoncons::json* platform_video_override = nullptr);

[[nodiscard]] jsoncons::json prepare_import_video(
    const std::filesystem::path& root, const std::string& relative, const std::string& revision,
    std::uint64_t budget, const std::filesystem::path& cache_root, unsigned height,
    const MediaPreparationOptions& options = {}, unsigned max_width = 0, unsigned max_height = 0);

// Prepare a single distribution-quality video directly from source into the
// shared content-addressed cache without running a full package export.
[[nodiscard]] jsoncons::json prepare_export_video(const std::filesystem::path& root,
                                                  const std::string& relative,
                                                  const std::string& revision, std::uint64_t budget,
                                                  const std::filesystem::path& cache_root,
                                                  const EffectiveVideoPictureRecipe& recipe,
                                                  const MediaPreparationOptions& options = {});

// Inspect whether a verified prepared video already exists in the local cache
// for the given source revision and distribution recipe without invoking FFmpeg.
[[nodiscard]] jsoncons::json inspect_prepared_video_cache_entry(
    const std::filesystem::path& root, const std::string& relative, const std::string& revision,
    const std::filesystem::path& cache_root, const EffectiveVideoPictureRecipe& recipe);

// Prepare or reuse one demanded Video Asset (picture, optional alpha, optional
// extracted cinematic audio) for live Play hot-installation.
[[nodiscard]] jsoncons::json prepare_single_runtime_video(
    const std::filesystem::path& root, const std::string& asset_id, const std::string& relative,
    const std::string& revision, std::uint64_t budget, const std::filesystem::path& cache_root,
    unsigned height, bool cinematic, const jsoncons::json& subtitles,
    const MediaPreparationOptions& options = {}, unsigned max_width = 0, unsigned max_height = 0);

// The render supervisor owns this unique cache work directory's lifetime,
// including termination before the media compiler can unwind its RAII.
[[nodiscard]] std::filesystem::path
focused_media_work_directory(const std::filesystem::path& cache_root,
                             const std::filesystem::path& private_root);

// Prepare runtime video and Audio Asset files. Failure is an exception; the
// caller discards the candidate artifact.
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
    std::vector<PreparedMediaLease>* out_leases = nullptr, unsigned working_height = 0,
    const MediaPreparationOptions& options = {});

// Decodes the first audio stream of one file to mono samples with the pinned FFmpeg.
[[nodiscard]] std::vector<float> decode_mono_audio(const std::filesystem::path& source,
                                                   std::uint32_t sample_rate,
                                                   const MediaPreparationOptions& options = {},
                                                   std::string_view input_format = {});

} // namespace noveltea::cli
