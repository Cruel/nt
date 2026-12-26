#pragma once
#ifndef NOVELTEA_CORE_DEFERRED_VIDEO_HPP
#define NOVELTEA_CORE_DEFERRED_VIDEO_HPP

#include <chrono>
#include <cstdint>

namespace noveltea::core {

// Only editor Play may defer the endpoint. The realization backend must resolve
// it from prepared media before starting any clock or emitting start markers.
inline constexpr auto deferred_video_duration = std::chrono::milliseconds::max();
inline constexpr auto deferred_video_duration_ms =
    static_cast<std::uint64_t>(deferred_video_duration.count());

} // namespace noveltea::core

#endif // NOVELTEA_CORE_DEFERRED_VIDEO_HPP
