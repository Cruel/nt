#pragma once

#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/subtitles.hpp"
#include "noveltea/render/material.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace noveltea::core {

enum class RuntimePackageKind : std::uint8_t {
    Runtime,
    Editable
};

struct RuntimePackageEntry {
    std::string path;
    std::uint64_t size = 0;
    std::optional<std::string> checksum;
};

struct RuntimePackageProjectIdentity {
    std::string name;
    std::string version;
};

struct RuntimePackageDisplay {
    compiled::ReferenceResolution reference_resolution;
    compiled::WorldRasterPolicy world_raster_policy;
    std::string bar_color;
};

struct RuntimePackageAccessibility {
    compiled::AccessibilityScalePolicy ui_scale;
    compiled::AccessibilityScalePolicy text_scale;
};

struct RuntimePackageDesktopLaunch {
    std::uint32_t initial_width = 0;
    std::uint32_t initial_height = 0;
    std::vector<std::string> arguments;
};

struct RuntimePackageWebLaunch {
    compiled::DisplayOrientation orientation;
    std::string query;
};

struct RuntimePackageAndroidLaunch {
    compiled::DisplayOrientation orientation;
    std::string gradle_property;
    std::string screen_orientation;
};

struct RuntimePackagePlatformLaunch {
    compiled::DisplayOrientation orientation;
    RuntimePackageDesktopLaunch desktop;
    RuntimePackageWebLaunch web;
    RuntimePackageAndroidLaunch android;
};

struct RuntimePackageShaderMaterials {
    std::string entry;
    std::string schema;
    bool sources_stripped = true;
};

struct RuntimePackageManifest {
    RuntimePackageKind kind = RuntimePackageKind::Runtime;
    std::string created_by;
    RuntimePackageProjectIdentity project;
    std::optional<RuntimePackageDisplay> display;
    std::optional<RuntimePackageAccessibility> accessibility;
    std::optional<RuntimePackagePlatformLaunch> platform;
    std::vector<std::string> shader_variants;
    std::optional<RuntimePackageShaderMaterials> shader_materials;
    std::vector<RuntimePackageEntry> entries;
    std::set<std::string> required_features{};
};

// Archive readers calculate this inventory from actual package entries. The manifest decoder does
// not trust manifest sizes or checksums as evidence about archive contents.
struct RuntimePackageFile {
    std::string path;
    std::uint64_t size = 0;
    std::optional<std::string> checksum;
};

struct PreparedVideoSample {
    std::uint64_t duration_ms = 0;
    bool operator==(const PreparedVideoSample&) const = default;
};

struct PreparedBrowserVideo {
    std::string path;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    bool operator==(const PreparedBrowserVideo&) const = default;
};

struct PreparedVideoAlpha {
    std::string content_hash;
    std::string path;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    bool operator==(const PreparedVideoAlpha&) const = default;
};

struct PreparedVideoAudio {
    std::string content_hash;
    std::string path;
    std::uint64_t duration_ms = 0;
    bool operator==(const PreparedVideoAudio&) const = default;
};

struct PreparedVideoSubtitle {
    std::string locale;
    std::string content_hash;
    std::string path;
    SubtitleFormat format = SubtitleFormat::Srt;
    std::uint64_t cue_count = 0;
    bool operator==(const PreparedVideoSubtitle&) const = default;
};

struct PreparedVideo {
    AssetId asset;
    std::string content_hash;
    PreparedBrowserVideo browser_video;
    std::vector<PreparedVideoSample> samples;
    std::optional<PreparedVideoAlpha> alpha_webp = std::nullopt;
    std::optional<PreparedVideoAlpha> mask_alpha_webp = std::nullopt;
    std::optional<PreparedVideoAudio> cinematic_audio = std::nullopt;
    std::vector<PreparedVideoSubtitle> cinematic_subtitles = {};
    [[nodiscard]] const PreparedVideoSubtitle* find_subtitle(std::string_view locale) const noexcept
    {
        for (const auto& track : cinematic_subtitles)
            if (track.locale == locale)
                return &track;
        return nullptr;
    }
    // Every private package file this video needs. Inventories must use this list.
    [[nodiscard]] std::vector<std::string> file_paths() const;
    bool operator==(const PreparedVideo&) const = default;
};

struct PreparedVideoMotionFrame {
    std::uint64_t logical_duration_ms = 0;
    std::size_t source_sample_index = 0;
    std::uint64_t source_time_ms = 0;
    std::uint64_t source_duration_ms = 0;
    bool operator==(const PreparedVideoMotionFrame&) const = default;
};

struct PlaceholderVideo {
    AssetId asset;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    std::uint64_t duration_ms = 0;
    std::vector<PreparedVideoSample> samples;
    std::optional<std::string> source_revision = std::nullopt;
    bool operator==(const PlaceholderVideo&) const = default;
};

struct ResolvedPreparedVideoMotion {
    std::string content_hash;
    PreparedBrowserVideo browser_video;
    std::optional<PreparedVideoAlpha> alpha_webp = std::nullopt;
    std::uint64_t source_duration_ms = 0;
    std::optional<std::uint64_t> alpha_source_duration_ms = std::nullopt;
    std::optional<std::string> static_image_mask_path = std::nullopt;
    std::vector<PreparedVideoMotionFrame> frames;
    compiled::VideoFiltering filtering = compiled::VideoFiltering::Linear;
    bool is_placeholder = false;
    bool operator==(const ResolvedPreparedVideoMotion&) const = default;
};

[[nodiscard]] inline std::optional<std::uint64_t>
prepared_video_duration_ms(const PreparedVideo& video) noexcept
{
    std::uint64_t duration = 0;
    for (const auto& sample : video.samples) {
        if (sample.duration_ms == 0 ||
            sample.duration_ms > std::numeric_limits<std::uint64_t>::max() - duration)
            return std::nullopt;
        duration += sample.duration_ms;
    }
    return duration > 0 ? std::optional{duration} : std::nullopt;
}

[[nodiscard]] inline std::optional<std::uint64_t>
prepared_video_duration_ms(const ResolvedPreparedVideoMotion& motion) noexcept
{
    std::uint64_t duration = 0;
    for (const auto& frame : motion.frames) {
        if (frame.logical_duration_ms == 0 ||
            frame.logical_duration_ms > std::numeric_limits<std::uint64_t>::max() - duration)
            return std::nullopt;
        duration += frame.logical_duration_ms;
    }
    return duration > 0 ? std::optional{duration} : std::nullopt;
}

[[nodiscard]] inline std::optional<ResolvedPreparedVideoMotion> resolve_prepared_video_motion(
    const PreparedVideo& video,
    const std::optional<compiled::VideoAnimationSourceRange>& source_range = std::nullopt,
    const std::optional<compiled::VideoFrameSampling>& frame_sampling = std::nullopt)
{
    const auto source_duration = prepared_video_duration_ms(video);
    if (!source_duration || video.samples.empty())
        return std::nullopt;
    std::vector<std::uint64_t> source_starts;
    source_starts.reserve(video.samples.size());
    std::uint64_t cursor = 0;
    for (const auto& sample : video.samples) {
        source_starts.push_back(cursor);
        cursor += sample.duration_ms;
    }
    std::size_t first = 0;
    std::size_t end = video.samples.size();
    std::uint64_t range_start = 0;
    std::uint64_t logical_endpoint = *source_duration;
    if (source_range) {
        if (source_range->end_ms <= source_range->start_ms)
            return std::nullopt;
        range_start = source_range->start_ms;
        const std::uint64_t range_end = source_range->end_ms;
        while (first + 1 < video.samples.size() && source_starts[first + 1] <= range_start)
            ++first;
        end = first + 1;
        while (end < video.samples.size() && source_starts[end] < range_end)
            ++end;
        logical_endpoint = range_end - range_start;
    }
    if (logical_endpoint == 0 || first >= end)
        return std::nullopt;

    ResolvedPreparedVideoMotion resolved{
        .content_hash = video.content_hash,
        .browser_video = video.browser_video,
        .alpha_webp = video.alpha_webp,
        .source_duration_ms = *source_duration,
        .frames = {},
    };
    const auto mode =
        frame_sampling ? frame_sampling->mode : compiled::VideoFrameSamplingMode::Source;
    if (mode == compiled::VideoFrameSamplingMode::Source) {
        resolved.frames.reserve(end - first);
        for (std::size_t s = first; s < end; ++s) {
            const std::uint64_t from = s == first ? 0 : (source_starts[s] - range_start);
            const std::uint64_t to =
                s + 1 < end ? (source_starts[s + 1] - range_start) : logical_endpoint;
            if (to <= from)
                return std::nullopt;
            resolved.frames.push_back(
                {to - from, s, source_starts[s], video.samples[s].duration_ms});
        }
    } else if (mode == compiled::VideoFrameSamplingMode::RetainPercent) {
        if (!frame_sampling->percent || *frame_sampling->percent < 1 ||
            *frame_sampling->percent > 100)
            return std::nullopt;
        const std::size_t count = end - first;
        const std::size_t kept = std::min<std::size_t>(
            count, std::max<std::size_t>(
                       1, static_cast<std::size_t>(std::llround(
                              static_cast<double>(count) * (*frame_sampling->percent) / 100.0))));
        std::vector<std::size_t> kept_indices;
        kept_indices.reserve(kept);
        if (kept == 1) {
            kept_indices.push_back(first);
        } else if (kept < count) {
            const std::size_t last = count - 1;
            const std::size_t intervals = kept - 1;
            for (std::size_t n = 0; n < count; ++n) {
                if (n == 0 || n == last || (n * intervals) / last > ((n - 1) * intervals) / last)
                    kept_indices.push_back(first + n);
            }
        } else {
            for (std::size_t s = first; s < end; ++s)
                kept_indices.push_back(s);
        }
        resolved.frames.reserve(kept_indices.size());
        for (std::size_t k = 0; k < kept_indices.size(); ++k) {
            const std::size_t s = kept_indices[k];
            const std::uint64_t from = k == 0 ? 0 : (source_starts[s] - range_start);
            const std::uint64_t to = k + 1 < kept_indices.size()
                                         ? (source_starts[kept_indices[k + 1]] - range_start)
                                         : logical_endpoint;
            if (to <= from)
                return std::nullopt;
            resolved.frames.push_back(
                {to - from, s, source_starts[s], video.samples[s].duration_ms});
        }
    } else if (mode == compiled::VideoFrameSamplingMode::TargetFps) {
        if (!frame_sampling->fps || frame_sampling->fps->numerator == 0 ||
            frame_sampling->fps->denominator == 0)
            return std::nullopt;
        const long double step_ms = 1000.0L *
                                    static_cast<long double>(frame_sampling->fps->denominator) /
                                    static_cast<long double>(frame_sampling->fps->numerator);
        if (!std::isfinite(step_ms) || step_ms <= 0.0L)
            return std::nullopt;
        std::vector<std::uint64_t> trimmed_starts;
        trimmed_starts.reserve(end - first);
        for (std::size_t s = first; s < end; ++s)
            trimmed_starts.push_back(s == first ? 0 : (source_starts[s] - range_start));
        std::size_t local = 0;
        for (std::uint64_t k = 0;; ++k) {
            const std::uint64_t from =
                static_cast<std::uint64_t>(std::llround(static_cast<long double>(k) * step_ms));
            if (k > 0 && from >= logical_endpoint)
                break;
            const std::uint64_t next_rounded =
                static_cast<std::uint64_t>(std::llround(static_cast<long double>(k + 1) * step_ms));
            const std::uint64_t to =
                next_rounded < logical_endpoint ? next_rounded : logical_endpoint;
            if (to <= from)
                continue;
            const long double cutoff = (static_cast<long double>(k) + 0.5L) * step_ms;
            while (local + 1 < trimmed_starts.size() &&
                   static_cast<long double>(trimmed_starts[local + 1]) < cutoff)
                ++local;
            const std::size_t s = first + local;
            resolved.frames.push_back(
                {to - from, s, source_starts[s], video.samples[s].duration_ms});
            if (resolved.frames.size() > 65536)
                return std::nullopt;
            if (to >= logical_endpoint)
                break;
        }
    } else {
        return std::nullopt;
    }
    return resolved.frames.empty() ? std::nullopt : std::optional{std::move(resolved)};
}

constexpr std::uint64_t video_mask_duration_tolerance_ms = 34;

[[nodiscard]] inline std::optional<std::string>
validate_video_mask_timeline(const PreparedVideo& picture, const PreparedVideo& mask,
                             const compiled::VideoVisual& visual)
{
    const auto picture_duration = prepared_video_duration_ms(picture);
    const auto mask_duration = prepared_video_duration_ms(mask);
    if (!picture_duration || picture.samples.empty())
        return "Picture video has no valid duration.";
    if (!mask_duration || mask.samples.empty())
        return "External video mask has no valid duration.";
    std::uint64_t max_frame_ms = video_mask_duration_tolerance_ms;
    for (const auto& s : picture.samples)
        if (s.duration_ms > max_frame_ms)
            max_frame_ms = s.duration_ms;
    for (const auto& s : mask.samples)
        if (s.duration_ms > max_frame_ms)
            max_frame_ms = s.duration_ms;
    if (visual.end_ms) {
        if (*mask_duration + max_frame_ms < *visual.end_ms)
            return "External video mask duration (" + std::to_string(*mask_duration) +
                   " ms) is shorter than the trimmed end (" + std::to_string(*visual.end_ms) +
                   " ms).";
    } else {
        const auto diff = *mask_duration > *picture_duration ? *mask_duration - *picture_duration
                                                             : *picture_duration - *mask_duration;
        if (diff > max_frame_ms)
            return "External video mask duration (" + std::to_string(*mask_duration) +
                   " ms) does not match picture duration (" + std::to_string(*picture_duration) +
                   " ms).";
    }
    return std::nullopt;
}

[[nodiscard]] inline std::optional<std::uint64_t>
placeholder_video_duration_ms(const PlaceholderVideo& placeholder) noexcept
{
    std::uint64_t duration = 0;
    for (const auto& sample : placeholder.samples) {
        if (sample.duration_ms == 0 ||
            sample.duration_ms > std::numeric_limits<std::uint64_t>::max() - duration)
            return std::nullopt;
        duration += sample.duration_ms;
    }
    return duration > 0 ? std::optional{duration} : std::nullopt;
}

[[nodiscard]] inline std::optional<ResolvedPreparedVideoMotion> resolve_placeholder_video_motion(
    const PlaceholderVideo& placeholder,
    const std::optional<compiled::VideoAnimationSourceRange>& source_range = std::nullopt,
    const std::optional<compiled::VideoFrameSampling>& frame_sampling = std::nullopt)
{
    const auto duration = placeholder_video_duration_ms(placeholder);
    if (!duration || (source_range && source_range->end_ms > *duration))
        return std::nullopt;
    PreparedVideo view{
        .asset = placeholder.asset,
        .content_hash = "placeholder:" + placeholder.asset.text(),
        .browser_video = {.path = {}, .width = placeholder.width, .height = placeholder.height},
        .samples = placeholder.samples,
    };
    auto resolved = resolve_prepared_video_motion(view, source_range, frame_sampling);
    if (resolved)
        resolved->is_placeholder = true;
    return resolved;
}

[[nodiscard]] inline std::optional<ResolvedPreparedVideoMotion>
resolve_direct_placeholder_video_motion(const PlaceholderVideo& placeholder,
                                        const compiled::VideoVisual& video)
{
    const auto duration = placeholder_video_duration_ms(placeholder);
    if (!duration || !valid_motion_policy(video.policy()))
        return std::nullopt;
    auto resolved = resolve_placeholder_video_motion(
        placeholder,
        compiled::VideoAnimationSourceRange{video.start_ms, video.end_ms.value_or(*duration)});
    if (!resolved)
        return std::nullopt;
    resolved->filtering = video.filtering;
    return resolved;
}

[[nodiscard]] inline std::optional<ResolvedPreparedVideoMotion>
resolve_direct_video_motion(const PreparedVideo& prepared, const compiled::VideoVisual& video)
{
    const auto duration = prepared_video_duration_ms(prepared);
    if (!duration || !valid_motion_policy(video.policy()))
        return std::nullopt;
    auto resolved = resolve_prepared_video_motion(
        prepared,
        compiled::VideoAnimationSourceRange{video.start_ms, video.end_ms.value_or(*duration)});
    if (!resolved)
        return std::nullopt;
    resolved->filtering = video.filtering;
    if (video.transparency.mode != compiled::VideoTransparencyMode::Auto)
        resolved->alpha_webp.reset();
    return resolved;
}

[[nodiscard]] inline std::size_t prepared_video_frame_at(const ResolvedPreparedVideoMotion& motion,
                                                         std::uint64_t time_ms) noexcept
{
    for (std::size_t index = 0; index < motion.frames.size(); ++index) {
        if (time_ms < motion.frames[index].logical_duration_ms)
            return index;
        time_ms -= motion.frames[index].logical_duration_ms;
    }
    return motion.frames.empty() ? 0 : motion.frames.size() - 1;
}

// Normalized sub-rectangle [x, y, width, height] in [0, 1]^2 where aspect-preserved
// encoded video sits inside a logical Animation canvas (centered contain fit).
[[nodiscard]] inline std::array<float, 4>
prepared_video_content_rect(std::uint32_t canvas_width, std::uint32_t canvas_height,
                            std::uint16_t media_width, std::uint16_t media_height) noexcept
{
    if (canvas_width == 0 || canvas_height == 0 || media_width == 0 || media_height == 0)
        return {0.0f, 0.0f, 1.0f, 1.0f};
    const double canvas_aspect = static_cast<double>(canvas_width) / canvas_height;
    const double media_aspect = static_cast<double>(media_width) / media_height;
    if (std::abs(media_aspect - canvas_aspect) <= 1e-4 * std::max(canvas_aspect, media_aspect))
        return {0.0f, 0.0f, 1.0f, 1.0f};
    if (media_aspect > canvas_aspect) {
        const float height = static_cast<float>(canvas_aspect / media_aspect);
        return {0.0f, (1.0f - height) * 0.5f, 1.0f, height};
    }
    const float width = static_cast<float>(media_aspect / canvas_aspect);
    return {(1.0f - width) * 0.5f, 0.0f, width, 1.0f};
}

struct PreparedMediaCatalog {
    std::vector<PreparedVideo> videos;
    [[nodiscard]] const PreparedVideo* find_video(const AssetId& id) const noexcept
    {
        for (const auto& video : videos)
            if (video.asset == id)
                return &video;
        return nullptr;
    }
    bool operator==(const PreparedMediaCatalog&) const = default;
};

class LoadedCompiledPackage;

struct AssembleCompiledPackageOptions {
    // Editor Play "Wait when needed" mode: allow unready videos to be omitted
    // at load time and installed on first demand. Never enabled for .ntpkg
    // runtime packages or saved exports.
    bool allow_deferred_videos = false;
};

class PreparedResourceRegistries {
public:
    [[nodiscard]] const compiled::AssetResource* find_asset(const AssetId& id) const noexcept;
    [[nodiscard]] const compiled::LayoutResource* find_layout(const LayoutId& id) const noexcept;
    [[nodiscard]] const compiled::ScriptResource* find_script(const ScriptId& id) const noexcept;
    [[nodiscard]] const MaterialDefinition* find_material(const MaterialId& id) const noexcept;
    [[nodiscard]] const compiled::AssetResource*
    find_asset_by_alias(std::string_view alias) const noexcept;

private:
    friend class LoadedCompiledPackage;
    friend Result<LoadedCompiledPackage, Diagnostics> assemble_compiled_package(
        CompiledProject, RuntimePackageManifest, std::optional<ShaderMaterialProject>,
        std::vector<RuntimePackageFile>, PreparedMediaCatalog, AssembleCompiledPackageOptions);
    std::unordered_map<AssetId, std::size_t> asset_indexes;
    std::unordered_map<LayoutId, std::size_t> layout_indexes;
    std::unordered_map<ScriptId, std::size_t> script_indexes;
    std::unordered_map<std::string, std::size_t> material_indexes;
    std::unordered_map<std::string, std::size_t> asset_aliases;
    const CompiledProject* project = nullptr;
    const ShaderMaterialProject* shader_materials = nullptr;
};

class LoadedCompiledPackage {
public:
    LoadedCompiledPackage() = delete;
    LoadedCompiledPackage(const LoadedCompiledPackage&) = delete;
    LoadedCompiledPackage& operator=(const LoadedCompiledPackage&) = delete;
    LoadedCompiledPackage(LoadedCompiledPackage&& other) noexcept;
    LoadedCompiledPackage& operator=(LoadedCompiledPackage&& other) noexcept;

    [[nodiscard]] const CompiledProject& project() const noexcept { return m_project; }
    [[nodiscard]] const RuntimePackageManifest& manifest() const noexcept { return m_manifest; }
    [[nodiscard]] const std::optional<ShaderMaterialProject>& shader_materials() const noexcept
    {
        return m_shader_materials;
    }
    [[nodiscard]] const PreparedResourceRegistries& resources() const noexcept
    {
        return m_resources;
    }
    [[nodiscard]] const PreparedMediaCatalog& prepared_media() const noexcept
    {
        return m_prepared_media;
    }
    [[nodiscard]] bool allow_deferred_videos() const noexcept { return m_allow_deferred_videos; }
    [[nodiscard]] const std::vector<PlaceholderVideo>& placeholder_videos() const noexcept
    {
        return m_placeholder_videos;
    }
    [[nodiscard]] const PlaceholderVideo* find_placeholder_video(const AssetId& id) const noexcept;
    [[nodiscard]] Result<void, Diagnostics> install_placeholder_video(PlaceholderVideo placeholder);
    [[nodiscard]] Result<void, Diagnostics> install_prepared_video(PreparedVideo video);
    [[nodiscard]] Result<void, Diagnostics>
    install_runtime_localization_catalog(compiled::LocalizationCatalog catalog)
    {
        return m_project.install_runtime_localization_catalog(std::move(catalog));
    }
    void retain_runtime_localization_catalogs(std::string_view active_locale)
    {
        m_project.retain_runtime_localization_catalogs(active_locale);
    }

private:
    friend Result<LoadedCompiledPackage, Diagnostics> assemble_compiled_package(
        CompiledProject, RuntimePackageManifest, std::optional<ShaderMaterialProject>,
        std::vector<RuntimePackageFile>, PreparedMediaCatalog, AssembleCompiledPackageOptions);
    LoadedCompiledPackage(CompiledProject project, RuntimePackageManifest manifest,
                          std::optional<ShaderMaterialProject> shader_materials,
                          PreparedResourceRegistries resources, PreparedMediaCatalog prepared_media,
                          bool allow_deferred_videos = false);
    void rebind_registries() noexcept;

    CompiledProject m_project;
    RuntimePackageManifest m_manifest;
    std::optional<ShaderMaterialProject> m_shader_materials;
    PreparedResourceRegistries m_resources;
    PreparedMediaCatalog m_prepared_media;
    std::vector<PlaceholderVideo> m_placeholder_videos;
    bool m_allow_deferred_videos = false;
};

[[nodiscard]] Result<LoadedCompiledPackage, Diagnostics> assemble_compiled_package(
    CompiledProject project, RuntimePackageManifest manifest,
    std::optional<ShaderMaterialProject> shader_materials, std::vector<RuntimePackageFile> files,
    PreparedMediaCatalog prepared_media = {}, AssembleCompiledPackageOptions options = {});

} // namespace noveltea::core
