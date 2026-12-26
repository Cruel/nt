#pragma once
#ifndef NOVELTEA_CORE_AUDIO_LOOP_RANGE_HPP
#define NOVELTEA_CORE_AUDIO_LOOP_RANGE_HPP

#include <cstdint>
#include <optional>
#include <variant>

namespace noveltea::core::compiled {

inline constexpr std::uint64_t max_audio_time_ms = 9007199254740991ULL;
struct AudioLoopRange {
    std::uint64_t start_ms = 0;
    std::uint64_t end_ms = 0;
    [[nodiscard]] bool valid() const noexcept
    {
        return start_ms < end_ms && end_ms <= max_audio_time_ms;
    }
    bool operator==(const AudioLoopRange&) const = default;
};
struct FullAudioLoop {
    bool operator==(const FullAudioLoop&) const = default;
};
using AudioLoopOverride = std::variant<std::monostate, FullAudioLoop, AudioLoopRange>;
[[nodiscard]] inline bool valid_audio_loop_override(const AudioLoopOverride& value) noexcept
{
    const auto* range = std::get_if<AudioLoopRange>(&value);
    return !range || range->valid();
}

[[nodiscard]] inline std::optional<AudioLoopRange>
resolve_audio_loop_range(std::optional<AudioLoopRange> physical_default,
                         const AudioLoopOverride& policy) noexcept
{
    if (const auto* range = std::get_if<AudioLoopRange>(&policy))
        return *range;
    if (std::holds_alternative<FullAudioLoop>(policy))
        return std::nullopt;
    return physical_default;
}

} // namespace noveltea::core::compiled

#endif // NOVELTEA_CORE_AUDIO_LOOP_RANGE_HPP
