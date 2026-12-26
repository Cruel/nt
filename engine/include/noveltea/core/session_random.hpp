#pragma once
#ifndef NOVELTEA_CORE_SESSION_RANDOM_HPP
#define NOVELTEA_CORE_SESSION_RANDOM_HPP

#include <cstdint>

namespace noveltea::core {

// SplitMix64 uses only specified unsigned arithmetic, including wraparound.
[[nodiscard]] inline std::uint64_t advance_session_random(std::uint64_t& state) noexcept
{
    state += 0x9e3779b97f4a7c15ULL;
    std::uint64_t value = state;
    value = (value ^ (value >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27U)) * 0x94d049bb133111ebULL;
    return value ^ (value >> 31U);
}

[[nodiscard]] inline double advance_session_random_unit(std::uint64_t& state) noexcept
{
    constexpr double denominator = 9007199254740992.0;
    return static_cast<double>(advance_session_random(state) >> 11U) / denominator;
}

} // namespace noveltea::core

#endif // NOVELTEA_CORE_SESSION_RANDOM_HPP
