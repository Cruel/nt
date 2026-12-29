#pragma once

// Limits and file names shared by the CLI and the engine worker for Continuous Capture.
#include <algorithm>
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
inline constexpr const char* capture_pose_file = "poses.jsonl";

inline std::string capture_frame_name(std::uint64_t index)
{
    const auto digits = std::to_string(index);
    return "frame-" + std::string(6 - std::min<std::size_t>(6, digits.size()), '0') + digits +
           ".png";
}
} // namespace noveltea::cli
