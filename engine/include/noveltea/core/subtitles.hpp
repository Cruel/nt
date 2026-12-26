#pragma once
#ifndef NOVELTEA_CORE_SUBTITLES_HPP
#define NOVELTEA_CORE_SUBTITLES_HPP

#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::core {

inline constexpr std::size_t kMaxSubtitleFileBytes = 2u * 1024u * 1024u;
inline constexpr std::size_t kMaxSubtitleCues = 16384u;

enum class SubtitleFormat : std::uint8_t {
    Srt,
    WebVtt,
};

[[nodiscard]] std::string_view subtitle_format_name(SubtitleFormat format) noexcept;
[[nodiscard]] std::optional<SubtitleFormat>
subtitle_format_from_name(std::string_view name) noexcept;
[[nodiscard]] std::optional<SubtitleFormat>
detect_subtitle_format(std::string_view path, std::string_view content = {}) noexcept;

struct SubtitleCue {
    std::uint64_t start_ms = 0;
    std::uint64_t end_ms = 0;
    // Sanitized NovelTea rich-text safe for parse_rich_text(..., {.static_text = true}).
    std::string text;
    std::string plain_text;
    bool operator==(const SubtitleCue&) const = default;
};

struct SubtitleTrack {
    SubtitleFormat format = SubtitleFormat::Srt;
    std::vector<SubtitleCue> cues;
    bool operator==(const SubtitleTrack&) const = default;
};

struct SubtitleParseResult {
    SubtitleTrack track;
    // Non-fatal warnings (for example, stripped unsupported HTML/WebVTT tags or STYLE blocks).
    Diagnostics warnings;
};

struct ActiveSubtitleText {
    std::string rich_text;
    std::string plain_text;
    bool empty() const noexcept { return plain_text.empty(); }
};

[[nodiscard]] Result<SubtitleParseResult, Diagnostics>
parse_subtitle_track(std::string_view raw_bytes, SubtitleFormat format,
                     std::string source_path = {});

// Evaluates cues on the half-open interval [start_ms, end_ms).
[[nodiscard]] std::vector<const SubtitleCue*> active_subtitle_cues_at(const SubtitleTrack& track,
                                                                      std::uint64_t time_ms);

[[nodiscard]] ActiveSubtitleText active_subtitle_text_at(const SubtitleTrack& track,
                                                         std::uint64_t time_ms);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_SUBTITLES_HPP
