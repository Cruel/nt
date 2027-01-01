#pragma once

// Limits and file names shared by the CLI and the engine worker for Continuous Capture.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace noveltea::cli {
inline constexpr std::uint32_t capture_tick_rate = 120;
inline constexpr std::uint32_t capture_max_extent = 1920;
inline constexpr std::uint64_t capture_max_duration_ms = 60'000;
inline constexpr std::uint64_t capture_max_warmup_ms = 60'000;
inline constexpr std::uint64_t capture_max_timeout_ms = 3'600'000;
inline constexpr std::uint64_t capture_max_frames = 3600;
inline constexpr std::uint64_t capture_max_bytes = 4ULL * 1024 * 1024 * 1024;
inline constexpr std::uint64_t capture_speech_limit = 256ULL * 1024 * 1024;
inline constexpr const char* capture_pose_file = "poses.jsonl";
inline constexpr const char* capture_speech_file = "speech.jsonl";

inline std::uint64_t capture_frame_count_for_seconds(double duration_seconds, std::uint64_t fps)
{
    if (!(duration_seconds > 0.0) || fps == 0)
        return 0;
    const double scaled = duration_seconds * static_cast<double>(fps);
    const double nearest = std::round(scaled);
    if (std::abs(scaled - nearest) <= 1e-9)
        return static_cast<std::uint64_t>(nearest);
    return static_cast<std::uint64_t>(std::ceil(scaled));
}

inline std::string capture_frame_name(std::uint64_t index)
{
    const auto digits = std::to_string(index);
    return "frame-" + std::string(6 - std::min<std::size_t>(6, digits.size()), '0') + digits +
           ".png";
}
} // namespace noveltea::cli
