#pragma once
#ifndef NOVELTEA_CORE_MOTION_POLICY_HPP
#define NOVELTEA_CORE_MOTION_POLICY_HPP

#include <cmath>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace noveltea::core {

enum class LayoutClockDomain : std::uint8_t {
    Gameplay,
    UnscaledPresentation
};
enum class MotionRepeat : std::uint8_t {
    Once,
    Loop
};
struct MotionLoopRange {
    std::string start;
    std::string end;
    bool operator==(const MotionLoopRange&) const = default;
};
struct MotionPlaybackPolicy {
    MotionRepeat repeat = MotionRepeat::Loop;
    double rate = 1.0;
    LayoutClockDomain clock = LayoutClockDomain::Gameplay;
    std::optional<std::string> initial_marker;
    std::optional<MotionLoopRange> loop_range = std::nullopt;
    bool operator==(const MotionPlaybackPolicy&) const = default;
};
[[nodiscard]] inline bool valid_motion_policy(const MotionPlaybackPolicy& policy) noexcept
{
    return (policy.repeat == MotionRepeat::Once || policy.repeat == MotionRepeat::Loop) &&
           std::isfinite(policy.rate) && policy.rate > 0.0 &&
           (policy.clock == LayoutClockDomain::Gameplay ||
            policy.clock == LayoutClockDomain::UnscaledPresentation) &&
           (!policy.initial_marker || !policy.initial_marker->empty()) &&
           (!policy.loop_range ||
            (policy.repeat == MotionRepeat::Loop && !policy.loop_range->start.empty() &&
             !policy.loop_range->end.empty()));
}

// The same marker/rate/loop calculation drives every raster Sprite consumer.
// Reduce before multiplying extreme rates to retain deterministic Web behavior.
[[nodiscard]] inline long double
raster_motion_phase(const MotionPlaybackPolicy& policy, std::uint64_t duration,
                    std::optional<std::pair<std::uint64_t, std::uint64_t>> loop, long double anchor,
                    std::chrono::microseconds elapsed) noexcept
{
    const long double milliseconds =
        static_cast<long double>(std::max<std::int64_t>(0, elapsed.count())) / 1000.0L;
    const long double rate = policy.rate;
    if (policy.repeat == MotionRepeat::Once) {
        const auto remaining = std::max(0.0L, static_cast<long double>(duration) - anchor);
        return milliseconds > 0 && rate >= remaining / milliseconds
                   ? duration
                   : std::min(anchor + rate * milliseconds, static_cast<long double>(duration));
    }
    const auto [start_ms, end_ms] =
        loop.value_or(std::pair<std::uint64_t, std::uint64_t>{0, duration});
    const long double start = start_ms, end = end_ms, length = end - start;
    if (length <= 0)
        return 0;
    if (anchor < end && (milliseconds == 0 || rate < (end - anchor) / milliseconds))
        return anchor + rate * milliseconds;
    const auto whole_ms = std::floor(milliseconds);
    const auto fraction_ms = milliseconds - whole_ms;
    const auto advance = std::fmod(std::fmod(rate, length) * whole_ms, length) +
                         std::fmod(rate * fraction_ms, length);
    auto offset = std::fmod(anchor - start + advance, length);
    if (offset < 0)
        offset += length;
    return start + offset;
}

} // namespace noveltea::core

#endif // NOVELTEA_CORE_MOTION_POLICY_HPP
